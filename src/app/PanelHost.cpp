#include "PanelHost.h"
#include "../common/Log.h"
#include "../ptp/EosValues.h"
#include <algorithm>
#include <string>

using namespace panelipc;

PanelHost::~PanelHost()
{
    Disconnect();
    if (m_view)
        UnmapViewOfFile(m_view);
    if (m_section)
        CloseHandle(m_section);
    if (m_lock)
        CloseHandle(m_lock);
}

bool PanelHost::Init(HWND window, UINT exitMessage)
{
    m_window = window;
    m_exitMessage = exitMessage;
    m_lock = CreateMutexW(nullptr, FALSE, kLockName);
    m_section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, static_cast<DWORD>(kSectionBytes >> 32),
        static_cast<DWORD>(kSectionBytes), kSectionName);
    if (!m_lock || !m_section)
    {
        LOG(L"Panel: can't create the shared section (%lu)", GetLastError());
        return false;
    }
    m_view = static_cast<uint8_t*>(MapViewOfFile(m_section, FILE_MAP_ALL_ACCESS, 0, 0, kSectionBytes));
    if (!m_view)
    {
        LOG(L"Panel: can't map the shared section (%lu)", GetLastError());
        return false;
    }
    if (Lock())
    {
        Header* h = Head();
        h->magic = kMagic;
        h->version = kVersion;
        h->trayPid = GetCurrentProcessId();
        h->trayWindow = reinterpret_cast<uint64_t>(window);
        h->panelWindow = 0;
        Unlock();
    }
    return true;
}

bool PanelHost::Lock()
{
    DWORD r = WaitForSingleObject(m_lock, 200);
    return r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
}

void PanelHost::Unlock()
{
    ReleaseMutex(m_lock);
}

void PanelHost::Open()
{
    if (m_panel && IsWindow(m_panel))
    {
        if (IsIconic(m_panel))
            ShowWindow(m_panel, SW_RESTORE);
        SetForegroundWindow(m_panel);
        return;
    }
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring path = exe;
    path = path.substr(0, path.find_last_of(L'\\') + 1) + kPanelExe;
    std::wstring cmd = L"\"" + path + L"\"";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    AllowSetForegroundWindow(ASFW_ANY);
    if (!CreateProcessW(path.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
    {
        DWORD err = GetLastError();
        LOG(L"Panel: can't start %ls (%lu)", path.c_str(), err);
        std::wstring text = L"The control panel couldn't start (error " + std::to_wstring(err) + L").\n\n" + path +
            L"\n\nReinstalling Canon Old EOS Camera Driver should bring it back.";
        MessageBoxW(m_window, text.c_str(), L"Canon Old EOS Camera Driver", MB_ICONWARNING);
        return;
    }
    // The panel says Hello once its window is up; that is when we start watching its process.
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

void PanelHost::Close()
{
    if (m_panel && IsWindow(m_panel))
        PostMessageW(m_panel, WM_CLOSE, 0, 0);
    Disconnect();
}

void PanelHost::Connect(HWND panel)
{
    if (!panel || !IsWindow(panel))
        return;
    if (m_panel && m_panel != panel)
        Disconnect();
    if (m_panel == panel)
        return;

    DWORD pid = 0;
    GetWindowThreadProcessId(panel, &pid);
    m_process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (m_process)
    {
        // The callback runs on a pool thread, so only post back to the window.
        RegisterWaitForSingleObject(&m_wait, m_process, [](PVOID context, BOOLEAN) {
            auto* self = static_cast<PanelHost*>(context);
            PostMessageW(self->m_window, self->m_exitMessage, 0, 0);
        }, this, INFINITE, WT_EXECUTEONLYONCE);
    }
    m_panel = panel;
    if (Lock())
    {
        Head()->panelWindow = reinterpret_cast<uint64_t>(panel);
        Unlock();
    }
    m_previewSeq = 0;
    m_service.SetPreview(true);
    SetTimer(m_window, kPreviewTimer, 33, nullptr);
    Publish();
    LOG(L"Panel: connected (pid %lu)", pid);
}

void PanelHost::Disconnect()
{
    if (!m_panel && !m_process)
        return;
    if (m_wait)
    {
        UnregisterWaitEx(m_wait, INVALID_HANDLE_VALUE);
        m_wait = nullptr;
    }
    if (m_process)
    {
        CloseHandle(m_process);
        m_process = nullptr;
    }
    m_panel = nullptr;
    if (m_view && Lock())
    {
        Head()->panelWindow = 0;
        Unlock();
    }
    if (m_window)
        KillTimer(m_window, kPreviewTimer);
    m_service.SetPreview(false);
    LOG(L"Panel: disconnected");
}

void PanelHost::OnPanelExited()
{
    Disconnect();
}

void PanelHost::Publish()
{
    if (!m_view || !m_panel)
        return;
    ServiceSnapshot s = m_service.Snapshot();
    Snapshot out;
    out.state = s.state;
    out.cameraName = s.cameraName;
    out.status = s.status;
    out.virtualCamera = s.virtualCamera;
    out.liveView = s.liveView;
    out.clientStreaming = s.clientStreaming;
    out.fps = s.fps;
    out.outputWidth = s.outputWidth;
    out.outputHeight = s.outputHeight;
    for (const auto& p : s.properties)
    {
        const wchar_t* name = eos::PropertyName(p.code);
        if (!name)
            continue;
        Property q;
        q.code = p.code;
        q.value = p.value;
        q.readOnly = p.readOnly;
        q.name = name;
        q.display = eos::FormatProperty(p);
        const std::vector<uint32_t> values = p.allowed.empty() ? std::vector<uint32_t>{ p.value } : p.allowed;
        for (uint32_t v : values)
            q.choices.push_back({ v, eos::FormatValue(p.code, v) });
        out.properties.push_back(std::move(q));
    }
    std::copy(std::begin(s.controls), std::end(s.controls), out.controls);

    std::vector<uint8_t> bytes = Serialize(out);
    if (bytes.size() > kMaxSnapshotBytes)
    {
        LOG(L"Panel: snapshot too big (%zu bytes)", bytes.size());
        return;
    }
    if (!Lock())
        return;
    std::memcpy(m_view + kSnapshotOffset, bytes.data(), bytes.size());
    Header* h = Head();
    h->snapshotBytes = static_cast<uint32_t>(bytes.size());
    h->snapshotSeq++;
    Unlock();
}

void PanelHost::PumpPreview()
{
    if (!m_view || !m_panel)
        return;
    if (!m_service.Preview(m_preview, m_previewW, m_previewH, m_previewSeq))
        return;
    size_t bytes = static_cast<size_t>(m_previewW) * m_previewH * 4;
    if (bytes == 0 || bytes > kMaxPreviewBytes || bytes > m_preview.size())
        return;
    if (!Lock())
        return;
    std::memcpy(m_view + kPreviewOffset, m_preview.data(), bytes);
    Header* h = Head();
    h->previewWidth = m_previewW;
    h->previewHeight = m_previewH;
    h->previewSeq++;
    Unlock();
}

bool PanelHost::OnCopyData(const COPYDATASTRUCT* data)
{
    if (!data || data->dwData != kCopyDataTag || data->cbData != sizeof(CommandData) || !data->lpData)
        return false;
    CommandData c;
    std::memcpy(&c, data->lpData, sizeof(c));
    Handle(c);
    return true;
}

void PanelHost::Handle(const CommandData& c)
{
    using eos::EosCamera;
    switch (static_cast<Command>(c.command))
    {
    case Command::Hello:
        Connect(reinterpret_cast<HWND>(static_cast<intptr_t>(c.a)));
        break;
    case Command::Bye:
        Disconnect();
        break;
    case Command::AutoFocus:
        m_service.AutoFocus();
        break;
    case Command::FocusStep:
        if (c.a != 0)
            m_service.FocusStep(static_cast<int>(std::clamp<int64_t>(c.a, -3, 3)));
        break;
    case Command::TakePhoto:
        m_service.TakePhoto();
        break;
    case Command::PopupFlash:
        m_service.Post([](EosCamera& cam) {
            if (cam.IsConnected())
                cam.PopupFlash();
        });
        break;
    case Command::Magnify:
    {
        uint32_t mag = c.a >= 10 ? 10 : c.a >= 5 ? 5 : 1;
        m_service.Post([mag](EosCamera& cam) {
            if (cam.IsConnected() && cam.InLiveView())
                cam.SetLiveViewZoom(mag);
        });
        break;
    }
    case Command::SetProperty:
    {
        uint32_t code = static_cast<uint32_t>(c.a), value = static_cast<uint32_t>(c.b);
        if (!eos::PropertyName(code))
            break;
        m_service.Post([code, value](EosCamera& cam) {
            if (cam.IsConnected())
                cam.SetProperty(code, value);
            cam.PollEvents();
        });
        break;
    }
    case Command::SetControl:
        if (c.a >= 0 && c.a < static_cast<int64_t>(ipc::kControlCount))
            m_service.SetControl(static_cast<ipc::Control>(c.a), static_cast<LONG>(c.b), static_cast<LONG>(c.c));
        break;
    case Command::ResetImage:
        for (ipc::Control ctl : { ipc::Control::Zoom, ipc::Control::Pan, ipc::Control::Tilt, ipc::Control::Brightness,
                 ipc::Control::Contrast, ipc::Control::Saturation })
            m_service.SetControl(ctl, ipc::DefaultControl(ctl).def, ipc::kFlagManual);
        break;
    default:
        break;
    }
}
