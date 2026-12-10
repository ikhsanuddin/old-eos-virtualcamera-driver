#include "CameraService.h"
#include "../common/Ids.h"
#include "../common/Log.h"
#include "../ptp/EosValues.h"

#include <mfapi.h>
#include <shlobj.h>
#include <fstream>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cwctype>

using namespace eos;
using ipc::Control;

namespace
{
    // GUID_DEVINTERFACE_WPD
    constexpr GUID kWpdInterface = { 0x6ac27878, 0xa6fa, 0x4155, { 0xba, 0x85, 0xf9, 0x8f, 0x49, 0x1d, 0x4f, 0x33 } };

    std::wstring Lower(std::wstring s)
    {
        for (auto& ch : s)
            ch = static_cast<wchar_t>(std::towlower(ch));
        return s;
    }

    LONG Log2Round(double seconds) { return static_cast<LONG>(std::lround(std::log2(seconds))); }

    // Kelvin shown for Canon white-balance presets.
    LONG WbKelvin(uint32_t wb)
    {
        switch (wb)
        {
        case 1: return 5200;  // Daylight
        case 2: return 6000;  // Cloudy
        case 3: return 3200;  // Tungsten
        case 4: return 4000;  // Fluorescent
        case 5: return 6000;  // Flash
        case 8: return 7000;  // Shadow
        default: return 0;
        }
    }

    // Auto Lighting Optimizer raw (0 standard, 1 low, 2 strong, 3 off) <-> backlight level (0 off .. 3 strong).
    constexpr LONG kBacklightFromAlo[4] = { 2, 1, 3, 0 };
    constexpr uint32_t kAloFromBacklight[4] = { 3, 1, 0, 2 };

    bool CreativeMode(uint32_t mode) { return mode <= 5; } // P, Tv, Av, M, Bulb, A-DEP

    // KSCAMERA_EXTENDEDPROP_WBPRESET_* (1 cloudy, 2 daylight, 3 flash, 4 fluorescent, 5 tungsten, 6 candlelight) <-> Canon WB.
    uint32_t CanonWbFromPreset(LONG preset)
    {
        switch (preset)
        {
        case 1: return 2;
        case 2: return 1;
        case 3: return 5;
        case 4: return 4;
        case 5:
        case 6: return 3;
        default: return 0xFF;
        }
    }

    LONG PresetFromCanonWb(uint32_t wb)
    {
        switch (wb)
        {
        case 1: return 2;
        case 2: return 1;
        case 3: return 5;
        case 4: return 4;
        case 5: return 3;
        default: return 0;
        }
    }

    // Canon exposure-compensation byte (1/8-stop encoding) -> thirds of a stop.
    LONG ThirdsFromRaw(uint32_t raw) { return static_cast<LONG>(std::lround(ExposureCompensationStops(raw) * 3.0)); }

    // Nearest allowed shutter-speed code for a duration in seconds (0 if none).
    uint32_t NearestShutter(const Property& p, double seconds)
    {
        uint32_t best = 0;
        double bestDiff = 1e9;
        for (uint32_t raw : p.allowed)
        {
            double s = ShutterSeconds(raw);
            if (s <= 0 || seconds <= 0)
                continue;
            double diff = std::abs(std::log2(s / seconds));
            if (diff < bestDiff)
            {
                bestDiff = diff;
                best = raw;
            }
        }
        return best;
    }

    DWORD ReadDword(HKEY key, const wchar_t* name, DWORD def)
    {
        DWORD v = 0, size = sizeof(v), type = 0;
        if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(&v), &size) == ERROR_SUCCESS && type == REG_DWORD)
            return v;
        return def;
    }
}

bool CameraService::Start(HWND notifyWindow, UINT notifyMessage)
{
    m_notifyWindow = notifyWindow;
    m_notifyMessage = notifyMessage;
    m_quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m_deviceEvent = CreateEventW(nullptr, FALSE, TRUE, nullptr);
    if (!m_quit || !m_wake || !m_deviceEvent)
        return false;
    for (uint32_t i = 0; i < ipc::kControlCount; i++)
        m_controls[i] = ipc::DefaultControl(static_cast<Control>(i));
    LoadSettings();

    CM_NOTIFY_FILTER filter{};
    filter.cbSize = sizeof(filter);
    filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
    filter.u.DeviceInterface.ClassGuid = kWpdInterface;
    CONFIGRET cr = CM_Register_Notification(&filter, this, &CameraService::OnDeviceNotify, &m_notification);
    if (cr != CR_SUCCESS)
        LOG(L"Service: CM_Register_Notification failed %lu (falling back to polling)", cr);

    m_frameThread = std::thread([this] { FrameWorker(); });
    m_thread = std::thread([this] { Run(); });
    return true;
}

void CameraService::Stop()
{
    if (m_notification)
    {
        CM_Unregister_Notification(m_notification);
        m_notification = nullptr;
    }
    if (m_quit)
        SetEvent(m_quit);
    if (m_thread.joinable())
        m_thread.join();
    {
        std::lock_guard lock(m_frameLock);
        m_frameQuit = true;
    }
    m_frameCv.notify_all();
    if (m_frameThread.joinable())
        m_frameThread.join();
    for (HANDLE h : { m_quit, m_wake, m_deviceEvent })
        if (h)
            CloseHandle(h);
    m_quit = m_wake = m_deviceEvent = nullptr;
}

DWORD CALLBACK CameraService::OnDeviceNotify(HCMNOTIFICATION, PVOID context, CM_NOTIFY_ACTION action, PCM_NOTIFY_EVENT_DATA data, DWORD)
{
    auto* self = static_cast<CameraService*>(context);
    if (action == CM_NOTIFY_ACTION_DEVICEINTERFACEARRIVAL)
    {
        self->m_deviceChanged = true;
        SetEvent(self->m_deviceEvent);
    }
    else if (action == CM_NOTIFY_ACTION_DEVICEINTERFACEREMOVAL && data)
    {
        std::wstring link = Lower(data->u.DeviceInterface.SymbolicLink);
        std::lock_guard lock(self->m_deviceLock);
        if (!self->m_deviceId.empty() && link == self->m_deviceId)
        {
            self->m_removed = true;
            SetEvent(self->m_deviceEvent);
        }
    }
    return ERROR_SUCCESS;
}

// ---------------- UI-facing API ----------------

void CameraService::Post(Task task)
{
    {
        std::lock_guard lock(m_taskLock);
        m_tasks.push_back(std::move(task));
    }
    if (m_wake)
        SetEvent(m_wake);
}

void CameraService::SetControl(Control c, LONG value, LONG flags)
{
    Post([this, c, value, flags](EosCamera&) { ApplyControl(c, value, flags); });
}

void CameraService::FocusStep(int amount)
{
    Post([this, amount](EosCamera& cam) {
        if (!cam.IsConnected() || !m_liveView)
            return;
        HRESULT hr = cam.DriveLens(amount);
        if (IsPtpError(hr, rc::DeviceBusy))
        {
            Sleep(80);
            hr = cam.DriveLens(amount);
        }
        m_focusAuto = false;
        m_focusPos = std::clamp(m_focusPos + (amount > 0 ? 1 : -1) * (std::abs(amount) == 3 ? 10 : std::abs(amount) == 2 ? 3 : 1), 0, 100);
        LOG(L"Focus step %d: 0x%08X", amount, hr);
        PublishControls();
        UpdateSnapshot();
    });
}

void CameraService::AutoFocus()
{
    Post([this](EosCamera&) { ApplyControl(Control::Focus, m_focusPos, ipc::kFlagAuto); });
}

void CameraService::TakePhoto()
{
    Post([this](EosCamera& cam) {
        if (cam.IsConnected())
            CapturePhoto(nullptr);
    });
}

void CameraService::SetPreview(bool wanted)
{
    m_previewWanted = wanted;
    if (m_wake)
        SetEvent(m_wake);
}

ServiceSnapshot CameraService::Snapshot()
{
    std::lock_guard lock(m_snapshotLock);
    return m_snapshot;
}

bool CameraService::Preview(std::vector<uint8_t>& bgra, uint32_t& width, uint32_t& height, uint64_t& seq)
{
    std::lock_guard lock(m_previewLock);
    if (m_previewSeq == seq || m_previewBgra.empty())
        return false;
    bgra = m_previewBgra;
    width = m_previewW;
    height = m_previewH;
    seq = m_previewSeq;
    return true;
}

// ---------------- camera thread ----------------

void CameraService::Run()
{
    HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    LOG(L"Service: started");
    PublishState(ipc::CameraState::NoCamera, L"");

    ULONGLONG lastScan = 0, lastPoll = 0, lastKeepAlive = 0, demandLost = 0, liveRetryAt = 0;
    for (;;)
    {
        HANDLE handles[4] = { m_quit, m_wake, m_deviceEvent, nullptr };
        DWORD count = 3;
        if (m_shared.CommandEvent())
            handles[count++] = m_shared.CommandEvent();
        DWORD wait = WaitForMultipleObjects(count, handles, FALSE, m_nextWait);
        if (wait == WAIT_OBJECT_0)
            break;

        ULONGLONG now = GetTickCount64();
        if (!m_shared.IsOpen() && m_shared.TryOpen())
        {
            PublishState(m_state, m_status);
            PublishControls();
        }
        m_shared.Heartbeat();

        if (m_removed.exchange(false) && m_camera.IsConnected())
            HandleDisconnect(L"");

        RunTasks();
        ProcessCommands();

        if (!m_camera.IsConnected())
        {
            m_nextWait = 250;
            if (m_deviceChanged.exchange(false) || now - lastScan > 3000)
            {
                lastScan = now;
                TryConnect();
            }
            continue;
        }

        // Frame Server can briefly refuse a new virtual camera (e.g. right after the app restarted); retry.
        if (!m_vcam.Exists() && now - m_vcamRetry > 5000)
        {
            m_vcamRetry = now;
            if (SUCCEEDED(m_vcam.Create(m_camera.Name())))
            {
                PublishState(ipc::CameraState::Ready, L"");
                UpdateSnapshot();
            }
        }

        if (now - lastPoll >= (m_liveView ? 400u : 150u))
        {
            lastPoll = now;
            PollCamera();
            if (!m_camera.IsConnected())
                continue;
        }

        bool demand = m_shared.Demand() || m_previewWanted;
        if (demand)
        {
            demandLost = 0;
            if (!m_liveView && now >= liveRetryAt)
            {
                StartLive();
                if (!m_liveView)
                    liveRetryAt = now + 3000;
            }
        }
        else if (m_liveView)
        {
            if (!demandLost)
                demandLost = now;
            else if (now - demandLost > 2500)
                StopLive();
        }

        if (m_liveView)
        {
            FetchFrame();
            ULONGLONG ref = m_lastFrame ? m_lastFrame : m_liveStarted;
            if (m_liveView && GetTickCount64() - ref > 5000)
            {
                LOG(L"Service: live view stalled, restarting it");
                StopLive();
                liveRetryAt = GetTickCount64() + 500;
            }
        }
        else
        {
            m_nextWait = 100;
            if (now - lastKeepAlive > 60000)
            {
                lastKeepAlive = now;
                m_camera.KeepDeviceOn();
            }
        }

        if (now - m_fpsTick >= 1000)
        {
            uint32_t published = m_published;
            double fps = m_fpsTick ? (published - m_fpsBase) * 1000.0 / (now - m_fpsTick) : 0;
            m_fpsTick = now;
            m_fpsBase = published;
            if (std::abs(fps - m_fps) > 0.5 || (m_liveView && fps > 0))
            {
                m_fps = fps;
                UpdateSnapshot();
            }
        }
    }

    if (m_camera.IsConnected())
    {
        StopLive();
        m_camera.Disconnect();
    }
    m_vcam.Remove();
    m_shared.Detach();
    LOG(L"Service: stopped");
    MFShutdown();
    if (SUCCEEDED(co))
        CoUninitialize();
}

void CameraService::TryConnect()
{
    std::vector<WpdDeviceInfo> devices;
    HRESULT hr = WpdTransport::Enumerate(devices);
    if (FAILED(hr) || devices.empty())
    {
        if (m_state != ipc::CameraState::NoCamera)
            PublishState(ipc::CameraState::NoCamera, L"");
        return;
    }
    const WpdDeviceInfo& d = devices[0];
    PublishState(ipc::CameraState::Connecting, L"");
    hr = m_camera.Connect(d.id, d.friendlyName.empty() ? L"Canon EOS" : d.friendlyName);
    if (FAILED(hr))
    {
        LOG(L"Service: connect to '%ls' failed 0x%08X (PTP 0x%04X)", d.friendlyName.c_str(), hr, m_camera.LastResponseCode());
        PublishState(ipc::CameraState::Error, L"Can't talk to the camera. Is another camera app using it?");
        return;
    }
    {
        std::lock_guard lock(m_deviceLock);
        m_deviceId = Lower(d.id);
    }
    m_failures = 0;
    m_focusPos = 50;
    LOG(L"Service: connected to '%ls'", m_camera.Name().c_str());
    {
        // One line per property the camera reported: code = value [allowed values], for protocol work.
        for (const auto& p : m_camera.Properties())
        {
            if (!p.text.empty())
                continue;
            std::wstring line;
            wchar_t buf[32];
            for (size_t i = 0; i < p.allowed.size() && i < 24; i++)
            {
                swprintf_s(buf, L"%s%X", i ? L"," : L"", p.allowed[i]);
                line += buf;
            }
            LOG(L"Prop 0x%04X = 0x%X%ls [%ls]", p.code, p.value, p.readOnly ? L" (ro)" : L"", line.c_str());
        }
    }
    {
        std::wstring ops;
        for (uint16_t o : m_camera.VendorOps())
        {
            wchar_t b[8];
            swprintf_s(b, L"%04X ", o);
            ops += b;
        }
        LOG(L"Service: vendor ops %ls", ops.c_str());
    }
    PublishControls();
    PublishState(ipc::CameraState::Ready, L"");

    hr = m_vcam.Create(m_camera.Name());
    m_vcamRetry = GetTickCount64();
    if (FAILED(hr))
        PublishState(ipc::CameraState::Ready, L"Virtual camera not ready yet, retrying");
    UpdateSnapshot();
}

void CameraService::HandleDisconnect(const std::wstring& reason)
{
    LOG(L"Service: camera disconnected %ls", reason.c_str());
    m_liveView = false;
    m_camera.Disconnect();
    {
        std::lock_guard lock(m_deviceLock);
        m_deviceId.clear();
    }
    m_vcam.Remove();
    m_failures = 0;
    PublishState(ipc::CameraState::NoCamera, reason);
}

bool CameraService::TransportFailure(HRESULT hr)
{
    if (HRESULT_FACILITY(hr) == FACILITY_ITF)
        return false; // a PTP response code: the camera answered
    if (++m_failures >= 3)
    {
        HandleDisconnect(L"Lost connection to the camera");
        return true;
    }
    return false;
}

void CameraService::StartLive()
{
    HRESULT hr = m_camera.StartLiveView();
    if (FAILED(hr))
    {
        LOG(L"Service: start live view failed 0x%08X (PTP 0x%04X)", hr, m_camera.LastResponseCode());
        if (!TransportFailure(hr))
            PublishState(ipc::CameraState::Error, L"Live view failed. Check the mode dial, the card door and the camera menus");
        return;
    }
    m_liveView = true;
    m_liveStarted = GetTickCount64();
    m_lastFrame = 0;
    m_nextWait = 0;
    LOG(L"Service: live view on");
    PublishState(ipc::CameraState::Streaming, L"");
}

void CameraService::StopLive()
{
    if (!m_liveView)
        return;
    m_liveView = false;
    HRESULT hr = m_camera.StopLiveView();
    LOG(L"Service: live view off (0x%08X)", hr);
    if (m_camera.IsConnected())
        PublishState(ipc::CameraState::Ready, L"");
}

void CameraService::FetchFrame()
{
    LiveViewFrame frame;
    HRESULT hr = m_camera.GetLiveViewFrame(frame);
    if (hr == S_OK)
    {
        m_failures = 0;
        m_lastFrame = GetTickCount64();
        {
            std::lock_guard lock(m_frameLock);
            m_lastLiveJpeg = frame.jpeg;
            m_jpeg.swap(frame.jpeg);
            m_hasJpeg = true;
        }
        m_frameCv.notify_one();
        m_nextWait = 0;
    }
    else if (hr == S_FALSE)
    {
        m_nextWait = 4;
    }
    else
    {
        m_nextWait = 30;
        if (!TransportFailure(hr))
        {
            static ULONG logged = 0;
            if (logged++ < 20)
                LOG(L"Service: live view frame error 0x%08X (PTP 0x%04X)", hr, m_camera.LastResponseCode());
        }
    }
}

void CameraService::PollCamera()
{
    std::vector<uint32_t> changed;
    HRESULT hr = m_camera.PollEvents(&changed);
    if (FAILED(hr))
    {
        TransportFailure(hr);
        return;
    }
    if (!changed.empty())
    {
        PublishControls();
        UpdateSnapshot();
    }
}

void CameraService::RunTasks()
{
    std::deque<Task> tasks;
    {
        std::lock_guard lock(m_taskLock);
        tasks.swap(m_tasks);
    }
    for (auto& t : tasks)
        t(m_camera);
}

void CameraService::ProcessCommands()
{
    ipc::Command c;
    for (int i = 0; i < 32 && m_shared.NextCommand(c); i++)
        ApplyCommand(static_cast<ipc::CommandType>(c.type), static_cast<Control>(c.control), c.value, c.flags);
}

void CameraService::ApplyCommand(ipc::CommandType type, Control control, LONG value, LONG flags)
{
    switch (type)
    {
    case ipc::CommandType::SetControl: ApplyControl(control, value, flags); break;
    case ipc::CommandType::FocusRelative: DriveFocus(value); break;
    case ipc::CommandType::AutoFocus: ApplyControl(Control::Focus, m_focusPos, ipc::kFlagAuto); break;
    case ipc::CommandType::TakePhoto: if (m_camera.IsConnected()) CapturePhoto(nullptr); break;
    case ipc::CommandType::CapturePhoto: HandlePhotoRequest(value); break;
    default: break;
    }
}

namespace
{
    std::wstring PhotoFolder(std::wstring camera)
    {
        // The name comes from the USB device, so keep it to one plain folder name.
        for (wchar_t& ch : camera)
            if (ch < 32 || wcschr(L"\\/:*?\"<>|", ch))
                ch = L'_';
        std::wstring dir;
        PWSTR pictures = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, KF_FLAG_CREATE, nullptr, &pictures)))
            dir = pictures;
        CoTaskMemFree(pictures);
        if (dir.empty())
            return {};
        dir += L"\\" + camera;
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }

    std::wstring Widen(const std::string& s)
    {
        std::wstring w;
        for (char c : s)
            w.push_back(static_cast<unsigned char>(c));
        return w;
    }
}

void CameraService::HandlePhotoRequest(LONG id)
{
    std::vector<uint8_t> jpeg;
    HRESULT hr = HRESULT_FROM_WIN32(ERROR_NOT_READY);
    if (m_camera.IsConnected())
    {
        if (m_flashMode == 1)
        {
            HRESULT f = m_camera.PopupFlash();
            LOG(L"Photo request: pop up flash 0x%08X", f);
        }
        // The client's flash mode for this shot, through the camera's "Flash firing" menu setting (StroboFiring,
        // 0 = enable, 1 = disable). The built-in flash cannot be lowered over USB, so "off" must stop it firing.
        // The camera's own setting is restored afterwards.
        Property firing;
        bool haveFiring = m_camera.GetProperty(prop::StroboFiring, firing);
        uint32_t want = m_flashMode == 0 ? 1u : 0u;
        bool changed = false;
        if (haveFiring && firing.value != want)
        {
            m_camera.CancelAutoFocus(); // a client's AF keeps the camera busy
            HRESULT f = m_camera.SetPropertyWhenReady(prop::StroboFiring, want);
            changed = SUCCEEDED(f);
            m_camera.PollEvents();
            Property now;
            m_camera.GetProperty(prop::StroboFiring, now);
            LOG(L"Photo request: flash firing %u -> %u: 0x%08X (camera now reports %u)", firing.value, want, f, now.value);
        }
        hr = CapturePhoto(&jpeg);
        if (changed)
        {
            HRESULT f = m_camera.SetPropertyWhenReady(prop::StroboFiring, firing.value, 10000);
            LOG(L"Photo request: flash firing restored to %u: 0x%08X", firing.value, f);
        }
    }
    HRESULT result = S_OK;
    if (jpeg.empty())
    {
        // No full-size JPEG (focus failed, RAW-only quality...): answer with a live view frame so the client
        // is not left waiting. The status line tells the user why. Live view is off when only the photo
        // stream runs, so turn it on briefly (the main loop turns it off again when nobody streams).
        if (m_camera.IsConnected() && (!m_liveView || GetTickCount64() - m_lastFrame > 1500))
        {
            if (!m_liveView)
                StartLive();
            ULONGLONG since = GetTickCount64();
            ULONGLONG before = m_lastFrame;
            while (m_liveView && m_lastFrame == before && GetTickCount64() - since < 4000)
            {
                FetchFrame();
                if (m_lastFrame == before)
                    Sleep(60);
            }
        }
        std::lock_guard lock(m_frameLock);
        jpeg = m_lastLiveJpeg;
        result = jpeg.empty() ? (FAILED(hr) ? hr : E_FAIL) : S_FALSE;
    }
    m_shared.PublishPhoto(id, jpeg, result);
    LOG(L"Photo request %ld: capture 0x%08X, answered with %zu bytes (0x%08X)", id, hr, jpeg.size(), result);
}

HRESULT CameraService::CapturePhoto(std::vector<uint8_t>* jpeg)
{
    if (!m_camera.IsConnected())
        return HRESULT_FROM_WIN32(ERROR_NOT_READY);
    m_status = L"Taking photo…";
    UpdateSnapshot();

    // Allow for long exposures: shutter time plus download time.
    DWORD timeout = 20000;
    Property shutter;
    if (m_camera.GetProperty(prop::ShutterSpeed, shutter))
    {
        double sec = ShutterSeconds(shutter.value);
        if (sec > 0)
            timeout += static_cast<DWORD>(sec * 1000);
    }

    std::vector<eos::CapturedFile> files;
    ULONGLONG t0 = GetTickCount64();
    HRESULT hr = m_camera.CaptureToPc(files, timeout);
    LOG(L"Capture to PC: 0x%08X (PTP 0x%04X), %zu file(s) in %llu ms", hr, m_camera.LastResponseCode(), files.size(), GetTickCount64() - t0);

    std::wstring saved;
    const std::wstring dir = PhotoFolder(m_camera.Name());
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t stamp[32];
    swprintf_s(stamp, L"%04u-%02u-%02u %02u-%02u-%02u ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    for (auto& f : files)
    {
        std::wstring name = f.name.empty() ? (f.IsJpeg() ? L"IMG.JPG" : L"IMG.CR2") : Widen(f.name);
        std::wstring path = dir + L"\\" + stamp + name;
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(f.data.data()), static_cast<std::streamsize>(f.data.size()));
        bool ok = out.good();
        out.close();
        LOG(L"Photo %ls: %zu bytes -> %ls (%ls)", name.c_str(), f.data.size(), path.c_str(), ok ? L"saved" : L"WRITE FAILED");
        if (ok && (saved.empty() || f.IsJpeg()))
            saved = path;
        if (jpeg && f.IsJpeg() && jpeg->empty())
            *jpeg = std::move(f.data);
    }

    if (SUCCEEDED(hr) && !saved.empty())
        m_status = L"Photo saved: " + saved.substr(saved.find_last_of(L'\\') + 1);
    else if (hr == eos::PtpError(0xF001) || hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT))
        m_status = L"Photo not taken: the camera could not focus (too dark or too close?). Focus first or switch the lens to MF";
    else if (hr == eos::PtpError(0xF007) || hr == eos::PtpError(0xF008))
        m_status = L"Photo not taken: memory card problem (set \"Release shutter w/o card\" to Enable in the camera menu)";
    else if (hr == eos::PtpError(0xF003))
        m_status = L"Photo not taken: mirror lock-up is on";
    else
        m_status = L"Photo failed (camera refused)";
    m_lastPhoto = saved;
    UpdateSnapshot();
    return hr;
}

void CameraService::DriveFocus(int delta)
{
    if (!m_camera.IsConnected() || !m_liveView || delta == 0)
        return;
    int sign = delta > 0 ? 1 : -1;
    int remaining = std::abs(delta);
    for (int calls = 0; remaining > 0 && calls < 20; calls++)
    {
        int step = remaining >= 10 ? 3 : remaining >= 3 ? 2 : 1;
        int units = step == 3 ? 10 : step == 2 ? 3 : 1;
        HRESULT hr = m_camera.DriveLens(sign * step);
        if (IsPtpError(hr, rc::DeviceBusy))
        {
            Sleep(80);
            hr = m_camera.DriveLens(sign * step);
        }
        if (FAILED(hr))
        {
            LOG(L"Focus: DriveLens failed 0x%08X", hr);
            break;
        }
        remaining -= units;
        Sleep(40);
    }
}

void CameraService::ApplyControl(Control c, LONG value, LONG flags)
{
    const bool wantAuto = (flags & ipc::kFlagAuto) != 0;
    const bool connected = m_camera.IsConnected();
    HRESULT hr = S_OK;
    Property p;

    switch (c)
    {
    case Control::Zoom:
    case Control::Pan:
    case Control::Tilt:
    case Control::Brightness:
    case Control::Contrast:
    case Control::Saturation:
    {
        const ipc::ControlState d = ipc::DefaultControl(c);
        LONG v = std::clamp(value, d.min, d.max);
        {
            std::lock_guard lock(m_frameLock);
            switch (c)
            {
            case Control::Zoom: m_settings.zoom = v; break;
            case Control::Pan: m_settings.pan = v; break;
            case Control::Tilt: m_settings.tilt = v; break;
            case Control::Brightness: m_settings.adjust.brightness = v; break;
            case Control::Contrast: m_settings.adjust.contrast = v; break;
            default: m_settings.adjust.saturation = v; break;
            }
        }
        SaveSettings();
        break;
    }

    case Control::Exposure:
        if (connected && !wantAuto && m_camera.GetProperty(prop::ShutterSpeed, p))
        {
            if (uint32_t best = NearestShutter(p, std::exp2(static_cast<double>(value))))
                hr = m_camera.SetProperty(prop::ShutterSpeed, best);
        }
        break;

    case Control::ExposureTime:
        if (connected && !wantAuto && m_camera.GetProperty(prop::ShutterSpeed, p))
        {
            if (uint32_t best = NearestShutter(p, value / 1e7))
                hr = m_camera.SetProperty(prop::ShutterSpeed, best);
        }
        break;

    case Control::EvCompensation:
        if (connected && m_camera.GetProperty(prop::ExpCompensation, p) && !p.allowed.empty())
        {
            uint32_t best = p.allowed.front();
            double bestDiff = 1e9;
            for (uint32_t raw : p.allowed)
            {
                double diff = std::abs(ExposureCompensationStops(raw) - value / 3.0);
                if (diff < bestDiff)
                {
                    bestDiff = diff;
                    best = raw;
                }
            }
            hr = m_camera.SetProperty(prop::ExpCompensation, best);
        }
        break;

    case Control::Flash:
        m_flashMode = std::clamp<LONG>(value, 0, 2);
        if (connected && m_flashMode == 1)
            hr = m_camera.PopupFlash();
        break;

    case Control::WbPreset:
        if (connected)
        {
            uint32_t wb = CanonWbFromPreset(value);
            if (wb != 0xFF)
                hr = m_camera.SetProperty(prop::WhiteBalance, wb);
        }
        break;

    case Control::Iris:
        if (connected && m_camera.GetProperty(prop::Aperture, p))
        {
            uint32_t best = 0;
            double bestDiff = 1e9;
            for (uint32_t raw : p.allowed)
            {
                double f = ApertureFNumber(raw);
                if (f <= 0)
                    continue;
                double diff = std::abs(std::log2(f * 10.0 / std::max<LONG>(value, 1)));
                if (diff < bestDiff)
                {
                    bestDiff = diff;
                    best = raw;
                }
            }
            if (best)
                hr = m_camera.SetProperty(prop::Aperture, best);
        }
        break;

    case Control::Gain:
        if (connected && m_camera.GetProperty(prop::ISOSpeed, p))
        {
            uint32_t target = 0xFFFFFFFF;
            if (wantAuto)
            {
                if (std::find(p.allowed.begin(), p.allowed.end(), 0u) != p.allowed.end())
                    target = 0;
            }
            else
            {
                double bestDiff = 1e9;
                for (uint32_t raw : p.allowed)
                {
                    uint32_t iso = IsoNumber(raw);
                    if (!iso)
                        continue;
                    double diff = std::abs(std::log2(static_cast<double>(iso) / std::max<LONG>(value, 1)));
                    if (diff < bestDiff)
                    {
                        bestDiff = diff;
                        target = raw;
                    }
                }
            }
            if (target != 0xFFFFFFFF)
                hr = m_camera.SetProperty(prop::ISOSpeed, target);
        }
        break;

    case Control::WhiteBalance:
        if (connected && m_camera.GetProperty(prop::WhiteBalance, p))
        {
            if (wantAuto)
            {
                hr = m_camera.SetProperty(prop::WhiteBalance, 0);
            }
            else
            {
                uint32_t best = 0xFF;
                LONG bestDiff = LONG_MAX;
                for (uint32_t raw : p.allowed)
                {
                    if (raw == 5) // Flash duplicates Cloudy's 6000 K
                        continue;
                    LONG k = WbKelvin(raw);
                    if (!k)
                        continue;
                    LONG diff = std::abs(k - value);
                    if (diff < bestDiff)
                    {
                        bestDiff = diff;
                        best = raw;
                    }
                }
                if (best != 0xFF)
                    hr = m_camera.SetProperty(prop::WhiteBalance, best);
            }
        }
        break;

    case Control::Backlight:
        if (connected)
            hr = m_camera.SetProperty(prop::AloMode, kAloFromBacklight[std::clamp<LONG>(value, 0, 3)]);
        break;

    case Control::Focus:
        if (connected)
        {
            if (wantAuto)
            {
                m_focusAuto = true;
                if (m_liveView)
                {
                    hr = m_camera.AutoFocus();
                    if (IsPtpError(hr, rc::DeviceBusy))
                    {
                        Sleep(100);
                        hr = m_camera.AutoFocus();
                    }
                }
            }
            else
            {
                m_focusAuto = false;
                LONG target = std::clamp<LONG>(value, 0, 100);
                DriveFocus(target - m_focusPos);
                m_focusPos = target;
            }
        }
        break;

    default:
        break;
    }

    LOG(L"Control %u <- %ld (flags %ld): 0x%08X", static_cast<unsigned>(c), value, flags, hr);
    if (connected)
    {
        if (FAILED(hr))
            TransportFailure(hr);
        if (m_camera.IsConnected())
            m_camera.PollEvents();
    }
    PublishControls();
    UpdateSnapshot();
}

void CameraService::PublishControls()
{
    PipelineSettings s;
    {
        std::lock_guard lock(m_frameLock);
        s = m_settings;
    }
    auto set = [this](Control c, const ipc::ControlState& st) {
        m_controls[static_cast<uint32_t>(c)] = st;
        m_shared.SetControl(c, st);
    };
    auto software = [&](Control c, LONG v) {
        ipc::ControlState st = ipc::DefaultControl(c);
        st.value = v;
        set(c, st);
    };
    software(Control::Zoom, s.zoom);
    software(Control::Pan, s.pan);
    software(Control::Tilt, s.tilt);
    software(Control::Brightness, s.adjust.brightness);
    software(Control::Contrast, s.adjust.contrast);
    software(Control::Saturation, s.adjust.saturation);

    const bool connected = m_camera.IsConnected();
    Property p;
    uint32_t mode = connected && m_camera.GetProperty(prop::AutoExposureMode, p) ? p.value : 0xFFFF;

    // Shutter speed
    {
        ipc::ControlState st = m_controls[static_cast<uint32_t>(Control::Exposure)];
        if (connected && m_camera.GetProperty(prop::ShutterSpeed, p))
        {
            LONG lo = LONG_MAX, hi = LONG_MIN;
            for (uint32_t raw : p.allowed)
            {
                double sec = ShutterSeconds(raw);
                if (sec > 0)
                {
                    lo = std::min(lo, Log2Round(sec));
                    hi = std::max(hi, Log2Round(sec));
                }
            }
            if (lo < hi)
            {
                st.min = lo;
                st.max = hi;
            }
            double cur = ShutterSeconds(p.value);
            if (cur > 0)
                st.value = Log2Round(cur);
            st.def = std::clamp<LONG>(-5, st.min, st.max);
        }
        st.available = connected && (mode == 1 || mode == 3);
        st.flags = st.available ? ipc::kFlagManual : ipc::kFlagAuto;
        st.caps = ipc::kFlagManual;
        st.step = 1;
        set(Control::Exposure, st);
    }

    // Shutter as an exposure time in 100 ns units (extended control)
    {
        ipc::ControlState st = m_controls[static_cast<uint32_t>(Control::ExposureTime)];
        if (connected && m_camera.GetProperty(prop::ShutterSpeed, p))
        {
            LONG lo = LONG_MAX, hi = LONG_MIN;
            for (uint32_t raw : p.allowed)
            {
                double sec = ShutterSeconds(raw);
                if (sec > 0)
                {
                    LONG t = static_cast<LONG>(std::llround(sec * 1e7));
                    lo = std::min(lo, t);
                    hi = std::max(hi, t);
                }
            }
            if (lo < hi)
            {
                st.min = lo;
                st.max = hi;
            }
            double cur = ShutterSeconds(p.value);
            if (cur > 0)
                st.value = static_cast<LONG>(std::llround(cur * 1e7));
        }
        st.available = connected && (mode == 1 || mode == 3);
        st.flags = st.available ? ipc::kFlagManual : ipc::kFlagAuto;
        st.caps = ipc::kFlagAuto | ipc::kFlagManual;
        st.step = 1;
        st.value = std::clamp(st.value, st.min, st.max);
        st.def = std::clamp<LONG>(333333, st.min, st.max);
        set(Control::ExposureTime, st);
    }

    // Exposure compensation in thirds of a stop
    {
        ipc::ControlState st = ipc::DefaultControl(Control::EvCompensation);
        if (connected && m_camera.GetProperty(prop::ExpCompensation, p))
        {
            LONG lo = LONG_MAX, hi = LONG_MIN;
            for (uint32_t raw : p.allowed)
            {
                lo = std::min(lo, ThirdsFromRaw(raw));
                hi = std::max(hi, ThirdsFromRaw(raw));
            }
            if (lo < hi)
            {
                st.min = lo;
                st.max = hi;
            }
            st.value = std::clamp(ThirdsFromRaw(p.value), st.min, st.max);
            st.available = p.allowed.size() > 1;
        }
        set(Control::EvCompensation, st);
    }

    // Aperture
    {
        ipc::ControlState st = m_controls[static_cast<uint32_t>(Control::Iris)];
        if (connected && m_camera.GetProperty(prop::Aperture, p))
        {
            LONG lo = LONG_MAX, hi = LONG_MIN;
            for (uint32_t raw : p.allowed)
            {
                double f = ApertureFNumber(raw);
                if (f > 0)
                {
                    lo = std::min(lo, static_cast<LONG>(std::lround(f * 10)));
                    hi = std::max(hi, static_cast<LONG>(std::lround(f * 10)));
                }
            }
            if (lo < hi)
            {
                st.min = lo;
                st.max = hi;
            }
            double f = ApertureFNumber(p.value);
            if (f > 0)
                st.value = static_cast<LONG>(std::lround(f * 10));
            st.def = st.min;
        }
        st.available = connected && (mode == 2 || mode == 3);
        st.flags = st.available ? ipc::kFlagManual : ipc::kFlagAuto;
        st.caps = ipc::kFlagManual;
        st.step = 1;
        set(Control::Iris, st);
    }

    // ISO
    {
        ipc::ControlState st = m_controls[static_cast<uint32_t>(Control::Gain)];
        if (connected && m_camera.GetProperty(prop::ISOSpeed, p))
        {
            LONG lo = LONG_MAX, hi = LONG_MIN;
            bool hasAuto = false;
            for (uint32_t raw : p.allowed)
            {
                if (raw == 0)
                    hasAuto = true;
                if (uint32_t iso = IsoNumber(raw))
                {
                    lo = std::min(lo, static_cast<LONG>(iso));
                    hi = std::max(hi, static_cast<LONG>(iso));
                }
            }
            if (lo < hi)
            {
                st.min = lo;
                st.max = hi;
            }
            st.caps = ipc::kFlagManual | (hasAuto ? ipc::kFlagAuto : 0);
            if (p.value == 0)
                st.flags = ipc::kFlagAuto;
            else
            {
                st.flags = ipc::kFlagManual;
                if (uint32_t iso = IsoNumber(p.value))
                    st.value = static_cast<LONG>(iso);
            }
            st.value = std::clamp(st.value, st.min, st.max);
            st.def = std::clamp<LONG>(400, st.min, st.max);
        }
        st.available = connected && CreativeMode(mode);
        set(Control::Gain, st);
    }

    // White balance
    {
        ipc::ControlState st = m_controls[static_cast<uint32_t>(Control::WhiteBalance)];
        if (connected && m_camera.GetProperty(prop::WhiteBalance, p))
        {
            st.flags = p.value == 0 ? ipc::kFlagAuto : ipc::kFlagManual;
            if (LONG k = WbKelvin(p.value))
                st.value = k;
        }
        st.available = connected && CreativeMode(mode);
        set(Control::WhiteBalance, st);
    }

    // Flash for photos (built-in flash)
    {
        ipc::ControlState st = ipc::DefaultControl(Control::Flash);
        st.available = connected;
        st.value = m_flashMode;
        set(Control::Flash, st);
    }

    // White balance as a Windows preset
    {
        ipc::ControlState st = ipc::DefaultControl(Control::WbPreset);
        if (connected && m_camera.GetProperty(prop::WhiteBalance, p))
            st.value = PresetFromCanonWb(p.value);
        st.available = connected && CreativeMode(mode);
        set(Control::WbPreset, st);
    }

    // Auto Lighting Optimizer
    {
        ipc::ControlState st = ipc::DefaultControl(Control::Backlight);
        bool has = connected && m_camera.GetProperty(prop::AloMode, p);
        if (has)
            st.value = kBacklightFromAlo[p.value & 3];
        st.available = has;
        set(Control::Backlight, st);
    }

    // Focus
    {
        ipc::ControlState st = ipc::DefaultControl(Control::Focus);
        st.value = m_focusPos;
        st.flags = m_focusAuto ? ipc::kFlagAuto : ipc::kFlagManual;
        bool manualLens = connected && m_camera.GetProperty(prop::FocusMode, p) && p.value == 3;
        st.available = connected && !manualLens;
        set(Control::Focus, st);
    }
}

void CameraService::PublishState(ipc::CameraState state, const std::wstring& status)
{
    m_state = state;
    m_status = status;
    m_shared.SetState(state, m_camera.IsConnected() ? m_camera.Name() : std::wstring(L"Canon EOS"), status);
    UpdateSnapshot();
}

void CameraService::UpdateSnapshot()
{
    ServiceSnapshot s;
    s.state = m_state;
    s.cameraName = m_camera.IsConnected() ? m_camera.Name() : L"";
    s.status = m_status;
    s.virtualCamera = m_vcam.Exists();
    s.liveView = m_liveView;
    s.clientStreaming = m_shared.Demand();
    s.fps = m_fps;
    s.outputWidth = m_outW;
    s.outputHeight = m_outH;
    if (m_camera.IsConnected())
        s.properties = m_camera.Properties();
    std::copy(std::begin(m_controls), std::end(m_controls), std::begin(s.controls));
    {
        std::lock_guard lock(m_snapshotLock);
        s.serial = m_snapshot.serial + 1;
        m_snapshot = std::move(s);
    }
    Notify();
}

void CameraService::Notify()
{
    if (m_notifyWindow)
        PostMessageW(m_notifyWindow, m_notifyMessage, 0, 0);
}

// ---------------- frame worker ----------------

void CameraService::FrameWorker()
{
    HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    FramePipeline pipeline;
    HRESULT hr = pipeline.Initialize();
    if (FAILED(hr))
        LOG(L"Frames: WIC init failed 0x%08X", hr);

    std::vector<uint8_t> jpeg, nv12, bgra;
    ULONG errors = 0;
    for (;;)
    {
        PipelineSettings settings;
        {
            std::unique_lock lock(m_frameLock);
            m_frameCv.wait(lock, [this] { return m_frameQuit || m_hasJpeg; });
            if (m_frameQuit)
                break;
            jpeg.swap(m_jpeg);
            m_hasJpeg = false;
            settings = m_settings;
        }
        uint32_t w = 1280, h = 720;
        if (m_shared.Demand())
            m_shared.RequestedSize(w, h);
        bool preview = m_previewWanted;
        hr = pipeline.Process(jpeg, w, h, settings, nv12, preview ? &bgra : nullptr);
        if (FAILED(hr))
        {
            if (errors++ < 10)
                LOG(L"Frames: decode failed 0x%08X (%zu bytes)", hr, jpeg.size());
            continue;
        }
        m_outW = w;
        m_outH = h;
        if (m_shared.IsOpen())
            m_shared.Publish(nv12.data(), w, h);
        m_published++;
        if (preview)
        {
            std::lock_guard lock(m_previewLock);
            m_previewBgra.swap(bgra);
            m_previewW = w;
            m_previewH = h;
            m_previewSeq++;
        }
    }
    if (SUCCEEDED(co))
        CoUninitialize();
}

// ---------------- settings ----------------

void CameraService::LoadSettings()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kAppRegKey, 0, KEY_READ, &key) != ERROR_SUCCESS)
        return;
    std::lock_guard lock(m_frameLock);
    m_settings.zoom = static_cast<int>(ReadDword(key, L"Zoom", 100));
    m_settings.pan = static_cast<int>(static_cast<LONG>(ReadDword(key, L"Pan", 0)));
    m_settings.tilt = static_cast<int>(static_cast<LONG>(ReadDword(key, L"Tilt", 0)));
    m_settings.adjust.brightness = static_cast<int>(static_cast<LONG>(ReadDword(key, L"Brightness", 0)));
    m_settings.adjust.contrast = static_cast<int>(ReadDword(key, L"Contrast", 100));
    m_settings.adjust.saturation = static_cast<int>(ReadDword(key, L"Saturation", 100));
    m_settings.zoom = std::clamp(m_settings.zoom, 100, 400);
    m_settings.pan = std::clamp(m_settings.pan, -100, 100);
    m_settings.tilt = std::clamp(m_settings.tilt, -100, 100);
    m_settings.adjust.brightness = std::clamp(m_settings.adjust.brightness, -100, 100);
    m_settings.adjust.contrast = std::clamp(m_settings.adjust.contrast, 0, 200);
    m_settings.adjust.saturation = std::clamp(m_settings.adjust.saturation, 0, 200);
    RegCloseKey(key);
}

void CameraService::SaveSettings()
{
    PipelineSettings s;
    {
        std::lock_guard lock(m_frameLock);
        s = m_settings;
    }
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kAppRegKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    auto put = [key](const wchar_t* name, int v) {
        DWORD d = static_cast<DWORD>(v);
        RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&d), sizeof(d));
    };
    put(L"Zoom", s.zoom);
    put(L"Pan", s.pan);
    put(L"Tilt", s.tilt);
    put(L"Brightness", s.adjust.brightness);
    put(L"Contrast", s.adjust.contrast);
    put(L"Saturation", s.adjust.saturation);
    RegCloseKey(key);
}
