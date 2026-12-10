#include "EosCamera.h"
#include "../common/Log.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace eos
{
    namespace
    {
        uint16_t Rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
        std::string ReadAscii(const uint8_t* p, size_t max)
        {
            std::string s;
            for (size_t i = 0; i < max && p[i] && s.size() < 255; i++)
                s.push_back(static_cast<char>(p[i]));
            return s;
        }
        uint32_t Rd32(const uint8_t* p) { return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24)); }
        void Wr16(uint8_t* p, uint16_t v) { p[0] = static_cast<uint8_t>(v); p[1] = static_cast<uint8_t>(v >> 8); }
        void Wr32(uint8_t* p, uint32_t v) { p[0] = static_cast<uint8_t>(v); p[1] = static_cast<uint8_t>(v >> 8); p[2] = static_cast<uint8_t>(v >> 16); p[3] = static_cast<uint8_t>(v >> 24); }

        uint32_t MaskForType(PropType t, uint32_t raw)
        {
            switch (t)
            {
            case PropType::U8: case PropType::I8: return raw & 0xFF;
            case PropType::U16: case PropType::I16: return raw & 0xFFFF;
            default: return raw;
            }
        }
    }

    PropType PropertyType(uint32_t code)
    {
        switch (code)
        {
        case prop::PictureStyle:
        case prop::WhiteBalance:
        case prop::MeteringMode:
        case prop::ExpCompensation:
            return PropType::U8;

        case prop::Aperture:
        case prop::ShutterSpeed:
        case prop::ISOSpeed:
        case prop::ColorSpace:
        case prop::BatteryPower:
        case prop::DriveMode:
        case prop::AEB:
        case prop::BracketMode:
        case prop::QuickReviewTime:
        case prop::EVFMode:
        case prop::EVFRecordStatus:
        case prop::HighISONoiseReduction:
        case prop::AutoExposureMode:
        case 0xD138: // AEModeDial
        case 0xD11A: // DPOFVersion
            return PropType::U16;

        case prop::AutoPowerOff:
        case prop::WhiteBalanceAdjustA:
        case prop::WhiteBalanceAdjustB:
            return PropType::I32;

        case prop::Owner:
        case prop::Artist:
        case prop::Copyright:
        case prop::SerialNumber:
        case prop::LensName:
        case 0xD125: // CameraNickname
            return PropType::Str;

        case prop::CameraTime:
        case prop::AvailableShots:
        case prop::CaptureDestination:
        case 0xD10D: case 0xD10E: // WhiteBalanceXA/XB
        case 0xD11E: case 0xD11F: // CurrentStorage/CurrentFolder
        case prop::ShutterCounter:
        case prop::ModelID:
        case prop::LensID:
        case prop::StroboFiring:
        case 0xD1C7: // StroboDispState
        case prop::ExposureSimMode:
        case prop::ColorTemperature:
        case prop::AloMode:
        case prop::EVFColorTemp:
        case prop::LvAfSystem:
        case prop::FlashChargingState:
        case prop::EVFOutputDevice:
        case prop::FocusMode:
        case 0xD1BF: // MirrorLockupState
        case prop::LensStatus:
        case prop::TempStatus:
        case prop::DepthOfFieldPreview:
        case prop::EVFSharpness:
        case prop::EVFWBMode:
        case prop::BuiltinStroboMode:
        case 0xD1C8: // StroboETTL2Metering
        case 0xD1C9: // ContinousAFMode
        case prop::MovSize:
        case 0xD1B5: // EVFClickWBCoeffs
            return PropType::U32;

        default:
            return PropType::Unknown;
        }
    }

    bool PropertyIsReadOnly(uint32_t code)
    {
        switch (code)
        {
        case prop::FocusMode:          // set by the lens AF/MF switch
        case prop::AutoExposureMode:   // set by the mode dial on this body
        case prop::BatteryPower:
        case prop::ModelID:
        case prop::AvailableShots:
        case 0xD11E: case 0xD11F:
        case prop::LensStatus:
        case prop::TempStatus:
        case prop::ShutterCounter:
        case prop::SerialNumber:
        case prop::DepthOfFieldPreview:
        case prop::EVFRecordStatus:
        case prop::LensName:
        case prop::LensID:
        case prop::FlashChargingState:
        case 0xD10D: case 0xD10E:
            return true;
        default:
            return false;
        }
    }

    int32_t Property::SignedValue() const
    {
        switch (type)
        {
        case PropType::I8: return static_cast<int8_t>(value & 0xFF);
        case PropType::I16: return static_cast<int16_t>(value & 0xFFFF);
        case PropType::I32: return static_cast<int32_t>(value);
        default: return static_cast<int32_t>(value);
        }
    }

    EosCamera::~EosCamera()
    {
        Disconnect();
    }

    HRESULT EosCamera::Run(uint16_t opcode, std::initializer_list<uint32_t> params)
    {
        PtpResponse resp;
        HRESULT hr = m_transport.Execute(opcode, params, resp);
        m_lastResponse = resp.code;
        if (FAILED(hr))
            return hr;
        return resp.ok() ? S_OK : PtpError(resp.code);
    }

    bool EosCamera::SupportsOperation(uint16_t opcode) const
    {
        std::lock_guard lock(m_lock);
        if (m_vendorOps.empty())
            return true; // unknown: let the camera decide
        return std::find(m_vendorOps.begin(), m_vendorOps.end(), opcode) != m_vendorOps.end();
    }

    HRESULT EosCamera::Connect(const std::wstring& deviceId, const std::wstring& friendlyName)
    {
        std::lock_guard lock(m_lock);
        Disconnect();

        HRESULT hr = m_transport.Open(deviceId);
        if (FAILED(hr))
            return hr;
        m_name = friendlyName;

        m_transport.GetSupportedVendorOps(m_vendorOps);

        hr = Run(op::SetRemoteMode, { 1 });
        if (SUCCEEDED(hr))
            hr = Run(op::SetEventMode, { 1 });
        if (FAILED(hr))
        {
            m_transport.Close();
            return hr;
        }

        m_connected = true;
        PollEvents();
        for (int tries = 0; tries < 10 && m_props.find(prop::EVFOutputDevice) == m_props.end(); tries++)
        {
            Sleep(50);
            PollEvents();
        }
        return S_OK;
    }

    void EosCamera::Disconnect()
    {
        std::lock_guard lock(m_lock);
        if (m_connected)
        {
            StopLiveView();
            Run(op::SetEventMode, { 0 });
            Run(op::SetRemoteMode, { 0 });
        }
        m_transport.Close();
        m_connected = false;
        m_liveView = false;
        m_evfChanged = false;
        m_props.clear();
        m_vendorOps.clear();
    }

    HRESULT EosCamera::PollEvents(std::vector<uint32_t>* changed)
    {
        std::lock_guard lock(m_lock);
        if (!m_transport.IsOpen())
            return E_NOT_VALID_STATE;

        for (int i = 0; i < 32; i++)
        {
            std::vector<uint8_t> data;
            PtpResponse resp;
            HRESULT hr = m_transport.ExecuteRead(op::GetEvent, {}, data, resp);
            m_lastResponse = resp.code;
            if (FAILED(hr))
                return hr;
            if (!resp.ok())
                return PtpError(resp.code);

            size_t records = 0;
            ParseEvents(data, changed, records);
            if (records == 0)
                break;
        }
        return S_OK;
    }

    void EosCamera::StoreValue(Property& p, const uint8_t* data, size_t size)
    {
        switch (p.type)
        {
        case PropType::U8:
        case PropType::I8:
            if (size >= 1) p.value = data[0];
            break;
        case PropType::U16:
        case PropType::I16:
            if (size >= 2) p.value = Rd16(data);
            break;
        case PropType::U32:
        case PropType::I32:
            if (size >= 4) p.value = Rd32(data);
            break;
        case PropType::Str:
            p.text.assign(reinterpret_cast<const char*>(data), strnlen(reinterpret_cast<const char*>(data), size));
            break;
        default:
            p.value = size >= 4 ? Rd32(data) : size >= 2 ? Rd16(data) : size >= 1 ? data[0] : 0;
            break;
        }
    }

    void EosCamera::ParseEvents(const std::vector<uint8_t>& data, std::vector<uint32_t>* changed, size_t& records)
    {
        records = 0;
        size_t off = 0;
        while (off + 8 <= data.size())
        {
            const uint8_t* rec = data.data() + off;
            uint32_t size = Rd32(rec);
            uint32_t code = Rd32(rec + 4);
            if (size < 8 || off + size > data.size())
                break;
            if (size == 8 && code == 0)
                break;
            records++;

            auto touch = [&](uint32_t pc) -> Property&
            {
                Property& p = m_props[pc];
                if (p.code == 0)
                {
                    p.code = pc;
                    p.type = PropertyType(pc);
                    p.readOnly = PropertyIsReadOnly(pc);
                }
                return p;
            };

            if (m_traceEvents && code != ev::PropValueChanged && code != ev::AvailListChanged)
                LOG(L"Event 0x%04X size %u", code, size);
            else if (m_traceEvents && code == ev::PropValueChanged && size >= 16)
                LOG(L"Event prop 0x%04X = 0x%X", Rd32(rec + 8), Rd32(rec + 12));
            switch (code)
            {
            case ev::PropValueChanged:
                if (size >= 12)
                {
                    uint32_t pc = Rd32(rec + 8);
                    Property& p = touch(pc);
                    StoreValue(p, rec + 12, size - 12);
                    p.serial = ++m_propSerial;
                    if (changed)
                        changed->push_back(pc);
                }
                break;

            case ev::AvailListChanged:
                if (size >= 20)
                {
                    uint32_t pc = Rd32(rec + 8);
                    uint32_t listType = Rd32(rec + 12);
                    uint32_t count = Rd32(rec + 16);
                    Property& p = touch(pc);
                    p.allowed.clear();
                    if (listType == 3 && count < 4096 && 20ull + count * 4ull <= size)
                    {
                        p.allowed.reserve(count);
                        for (uint32_t i = 0; i < count; i++)
                            p.allowed.push_back(MaskForType(p.type, Rd32(rec + 20 + i * 4)));
                    }
                    p.serial = ++m_propSerial;
                    if (changed)
                        changed->push_back(pc);
                }
                break;

            case ev::ObjectAddedEx:
                if (size >= 44)
                {
                    PendingObject o;
                    o.handle = Rd32(rec + 8);
                    o.format = Rd16(rec + 16);
                    o.size = Rd32(rec + 28);
                    o.name = ReadAscii(rec + 40, size - 40);
                    m_newObjects.push_back(std::move(o));
                }
                break;

            case ev::RequestObjectTransfer:
                if (size >= 32)
                {
                    PendingObject o;
                    o.handle = Rd32(rec + 8);
                    o.format = Rd16(rec + 12);
                    o.size = Rd32(rec + 20);
                    o.name = ReadAscii(rec + 28, size - 28);
                    m_newObjects.push_back(std::move(o));
                }
                break;

            default:
                break;
            }
            off += size;
        }
    }

    HRESULT EosCamera::StartLiveView()
    {
        std::lock_guard lock(m_lock);
        if (!m_connected)
            return E_NOT_VALID_STATE;
        if (m_liveView)
            return S_OK;

        PollEvents();

        Property p;
        if (GetProperty(prop::EVFMode, p) && p.value != 1)
        {
            HRESULT hr = SetProperty(prop::EVFMode, 1);
            if (FAILED(hr) && !IsPtpError(hr, rc::DeviceBusy))
                return hr;
        }

        uint32_t current = 0;
        if (GetProperty(prop::EVFOutputDevice, p))
            current = p.value;
        if ((current & kEvfOutputPc) == 0)
        {
            HRESULT hr = SetProperty(prop::EVFOutputDevice, kEvfOutputPc);
            if (FAILED(hr))
                return hr;
            m_evfOutputBefore = current;
            m_evfChanged = true;
        }

        KeepDeviceOn();
        m_liveView = true;
        return S_OK;
    }

    HRESULT EosCamera::StopLiveView()
    {
        std::lock_guard lock(m_lock);
        if (!m_liveView)
            return S_OK;
        m_liveView = false;
        HRESULT hr = S_OK;
        if (m_evfChanged)
        {
            hr = SetProperty(prop::EVFOutputDevice, m_evfOutputBefore);
            m_evfChanged = false;
        }
        return hr;
    }

    HRESULT EosCamera::GetLiveViewFrame(LiveViewFrame& frame)
    {
        std::lock_guard lock(m_lock);
        frame = {};
        if (!m_liveView)
            return E_NOT_VALID_STATE;

        std::vector<uint8_t> data;
        PtpResponse resp;
        HRESULT hr = m_transport.ExecuteRead(op::GetViewFinderData, { 0x00200000, 0, 0 }, data, resp);
        m_lastResponse = resp.code;
        if (FAILED(hr))
            return hr;
        if (resp.code == rc::CanonNotReady || resp.code == rc::DeviceBusy)
            return S_FALSE;
        if (!resp.ok())
            return PtpError(resp.code);

        // Some bodies send a bare JPEG.
        if (data.size() > 2 && data[0] == 0xFF && data[1] == 0xD8)
        {
            frame.jpeg = std::move(data);
            return S_OK;
        }

        size_t off = 0;
        while (off + 8 <= data.size())
        {
            const uint8_t* rec = data.data() + off;
            uint32_t len = Rd32(rec);
            uint32_t type = Rd32(rec + 4);
            if (len < 8 || off + len > data.size())
                break;
            switch (type)
            {
            case 1:
            case 11:
                frame.jpeg.assign(rec + 8, rec + len);
                break;
            case 5:
                if (len >= 16)
                {
                    frame.hasZoomPosition = true;
                    frame.zoomX = Rd32(rec + 8);
                    frame.zoomY = Rd32(rec + 12);
                }
                break;
            case 8:
                if (len >= 36 && Rd32(rec + 8) >= 1)
                {
                    frame.hasAfFrame = true;
                    frame.afX = Rd32(rec + 20);
                    frame.afY = Rd32(rec + 24);
                    frame.afW = Rd32(rec + 28);
                    frame.afH = Rd32(rec + 32);
                }
                break;
            default:
                break;
            }
            off += len;
        }
        return frame.jpeg.empty() ? S_FALSE : S_OK;
    }

    HRESULT EosCamera::SetProperty(uint32_t code, uint32_t value)
    {
        std::lock_guard lock(m_lock);
        if (!m_transport.IsOpen())
            return E_NOT_VALID_STATE;

        PropType type = PropertyType(code);
        auto it = m_props.find(code);
        if (it != m_props.end() && it->second.type != PropType::Unknown)
            type = it->second.type;

        std::vector<uint8_t> payload(12, 0);
        Wr32(payload.data(), 12);
        Wr32(payload.data() + 4, code);
        switch (type)
        {
        case PropType::U8:
        case PropType::I8:
            payload[8] = static_cast<uint8_t>(value);
            break;
        case PropType::U16:
        case PropType::I16:
            Wr16(payload.data() + 8, static_cast<uint16_t>(value));
            break;
        default:
            Wr32(payload.data() + 8, value);
            break;
        }

        PtpResponse resp;
        HRESULT hr = m_transport.ExecuteWrite(op::SetDevicePropValueEx, {}, payload, resp);
        m_lastResponse = resp.code;
        if (FAILED(hr))
            return hr;
        return resp.ok() ? S_OK : PtpError(resp.code);
    }

    HRESULT EosCamera::SetPropertyString(uint32_t code, const std::string& value)
    {
        std::lock_guard lock(m_lock);
        if (!m_transport.IsOpen())
            return E_NOT_VALID_STATE;

        std::vector<uint8_t> payload(8 + value.size() + 1, 0);
        Wr32(payload.data(), static_cast<uint32_t>(payload.size()));
        Wr32(payload.data() + 4, code);
        memcpy(payload.data() + 8, value.data(), value.size());

        PtpResponse resp;
        HRESULT hr = m_transport.ExecuteWrite(op::SetDevicePropValueEx, {}, payload, resp);
        m_lastResponse = resp.code;
        if (FAILED(hr))
            return hr;
        return resp.ok() ? S_OK : PtpError(resp.code);
    }

    bool EosCamera::GetProperty(uint32_t code, Property& out) const
    {
        std::lock_guard lock(m_lock);
        auto it = m_props.find(code);
        if (it == m_props.end())
            return false;
        out = it->second;
        return true;
    }

    std::vector<Property> EosCamera::Properties() const
    {
        std::lock_guard lock(m_lock);
        std::vector<Property> list;
        list.reserve(m_props.size());
        for (const auto& [code, p] : m_props)
            list.push_back(p);
        return list;
    }

    HRESULT EosCamera::AutoFocus()
    {
        std::lock_guard lock(m_lock);
        return Run(op::DoAf, {});
    }

    HRESULT EosCamera::CancelAutoFocus()
    {
        std::lock_guard lock(m_lock);
        return Run(op::AfCancel, {});
    }

    HRESULT EosCamera::DriveLens(int amount)
    {
        if (amount == 0)
            return S_OK;
        std::lock_guard lock(m_lock);
        uint32_t step = static_cast<uint32_t>(std::min(std::abs(amount), 3));
        uint32_t value = amount < 0 ? step : (0x8000u | step);
        return Run(op::DriveLens, { value });
    }

    HRESULT EosCamera::SetLiveViewZoom(uint32_t magnification)
    {
        std::lock_guard lock(m_lock);
        return Run(op::Zoom, { magnification });
    }

    HRESULT EosCamera::SetLiveViewZoomPosition(uint32_t x, uint32_t y)
    {
        std::lock_guard lock(m_lock);
        return Run(op::ZoomPosition, { x, y });
    }

    HRESULT EosCamera::KeepDeviceOn()
    {
        std::lock_guard lock(m_lock);
        if (!SupportsOperation(op::KeepDeviceOn))
            return S_FALSE;
        return Run(op::KeepDeviceOn, {});
    }

    HRESULT EosCamera::PopupFlash()
    {
        std::lock_guard lock(m_lock);
        return Run(op::PopupBuiltinFlash, {});
    }

    HRESULT EosCamera::SetPropertyWhenReady(uint32_t code, uint32_t value, DWORD timeoutMs)
    {
        ULONGLONG start = GetTickCount64();
        HRESULT hr = SetProperty(code, value);
        while (IsPtpError(hr, rc::DeviceBusy) && GetTickCount64() - start < timeoutMs)
        {
            Sleep(150);
            PollEvents();
            hr = SetProperty(code, value);
        }
        return hr;
    }

    HRESULT EosCamera::CaptureWithoutAf()
    {
        std::lock_guard lock(m_lock);
        if (!SupportsOperation(op::RemoteReleaseOn))
            return E_NOTIMPL;
        HRESULT hr = Run(op::RemoteReleaseOn, { 3, 1 }); // 3 = full press, 1 = no AF
        for (int i = 0; i < 25 && IsPtpError(hr, rc::DeviceBusy); i++)
        {
            Sleep(200);
            hr = Run(op::RemoteReleaseOn, { 3, 1 });
        }
        HRESULT off = Run(op::RemoteReleaseOff, { 3 });
        LOG(L"Capture: press without AF 0x%08X, release 0x%08X", hr, off);
        return hr;
    }

    HRESULT EosCamera::Capture()
    {
        std::lock_guard lock(m_lock);
        // RemoteRelease (0x910F) focuses and shoots, and says why it refused (1 = no focus, 7 = card full / missing...).
        if (SupportsOperation(op::RemoteRelease))
        {
            PtpResponse resp;
            HRESULT hr = m_transport.Execute(op::RemoteRelease, {}, resp);
            for (int i = 0; i < 25 && SUCCEEDED(hr) && resp.code == rc::DeviceBusy; i++)
            {
                Sleep(200);
                hr = m_transport.Execute(op::RemoteRelease, {}, resp);
            }
            m_lastResponse = resp.code;
            uint32_t reason = resp.params.empty() ? 0 : resp.params[0];
            LOG(L"Capture: RemoteRelease 0x%08X response 0x%04X reason %u", hr, resp.code, reason);
            if (FAILED(hr))
                return hr;
            if (resp.ok())
                return reason == 0 ? S_OK : PtpError(static_cast<uint16_t>(0xF000 | (reason & 0xFFF)));
            if (resp.code != rc::OperationNotSupported)
                return PtpError(resp.code);
        }

        if (SupportsOperation(op::RemoteReleaseOn) && !m_vendorOps.empty())
        {
            // Press while the camera reports busy (AF still running, previous shot still being processed).
            auto press = [this](uint32_t mode) {
                HRESULT hr = Run(op::RemoteReleaseOn, { mode, 0 });
                for (int i = 0; i < 25 && IsPtpError(hr, rc::DeviceBusy); i++)
                {
                    Sleep(200);
                    hr = Run(op::RemoteReleaseOn, { mode, 0 });
                }
                return hr;
            };
            // 3 = "immediate": full press in one go (as libgphoto2 does); the camera focuses as needed.
            HRESULT hr = press(3);
            HRESULT off = Run(op::RemoteReleaseOff, { 3 });
            LOG(L"Capture: immediate press 0x%08X, release 0x%08X", hr, off);
            if (SUCCEEDED(hr))
                return hr;
            // Fallback: half press (AF), then full press.
            HRESULT half = press(1);
            HRESULT full = SUCCEEDED(half) ? press(2) : half;
            Run(op::RemoteReleaseOff, { 2 });
            Run(op::RemoteReleaseOff, { 1 });
            LOG(L"Capture: half 0x%08X full 0x%08X", half, full);
            return full;
        }

        PtpResponse resp;
        HRESULT hr = m_transport.Execute(op::RemoteRelease, {}, resp);
        m_lastResponse = resp.code;
        if (FAILED(hr))
            return hr;
        if (!resp.ok())
            return PtpError(resp.code);
        if (!resp.params.empty() && resp.params[0] != 0)
            return PtpError(static_cast<uint16_t>(0xF000 | (resp.params[0] & 0xFFF))); // release refused (1 = no focus)
        return S_OK;
    }

    HRESULT EosCamera::CaptureToPc(std::vector<CapturedFile>& files, DWORD timeoutMs)
    {
        std::lock_guard lock(m_lock);
        files.clear();
        if (!m_connected)
            return HRESULT_FROM_WIN32(ERROR_NOT_READY);

        // A live view AF started earlier (a client asked for auto focus) keeps the camera busy until it ends, which
        // in the dark is never: cancel it. The shot runs its own AF.
        if (SupportsOperation(op::AfCancel))
        {
            HRESULT cancel = Run(op::AfCancel, {});
            LOG(L"Capture: cancel AF 0x%08X", cancel);
            PollEvents();
        }

        Property dest;
        const uint32_t previous = GetProperty(prop::CaptureDestination, dest) ? dest.value : kCaptureToCard;
        HRESULT hr = S_OK;
        if (previous != kCaptureToPc)
        {
            // The camera reports busy for a moment after AF or a property change (e.g. a client just set its controls).
            hr = SetProperty(prop::CaptureDestination, kCaptureToPc);
            for (int i = 0; i < 40 && IsPtpError(hr, rc::DeviceBusy); i++)
            {
                Sleep(150);
                PollEvents();
                hr = SetProperty(prop::CaptureDestination, kCaptureToPc);
            }
            LOG(L"Capture: destination %u -> PC: 0x%08X", previous, hr);
            if (FAILED(hr))
                return hr;
        }
        hr = Run(op::PCHDDCapacity, { 0x0FFFFFFF, 0x00001000, 0x00000001 }); // "the PC has plenty of space"
        LOG(L"Capture: PCHDDCapacity 0x%08X", hr);

        auto restore = [&] {
            if (previous != kCaptureToPc)
                SetProperty(prop::CaptureDestination, previous);
        };

        PollEvents();
        m_newObjects.clear();
        m_traceEvents = true;
        struct TraceOff { bool& f; ~TraceOff() { f = false; } } traceOff{ m_traceEvents };
        hr = Capture();
        LOG(L"Capture: release 0x%08X (PTP 0x%04X)", hr, m_lastResponse);
        if (hr == PtpError(0xF001))
        {
            // AF could not lock (dark, low contrast): take the picture anyway, like a phone camera does.
            HRESULT noAf = CaptureWithoutAf();
            if (SUCCEEDED(noAf))
                hr = noAf;
        }
        if (FAILED(hr))
        {
            restore();
            return hr;
        }

        // Wait for the camera to announce the file(s); RAW+JPEG arrive as two objects close together.
        const ULONGLONG start = GetTickCount64();
        ULONGLONG lastNew = 0;
        size_t seen = 0;
        while (GetTickCount64() - start < timeoutMs)
        {
            PollEvents();
            if (m_newObjects.size() != seen)
            {
                seen = m_newObjects.size();
                lastNew = GetTickCount64();
            }
            if (seen && GetTickCount64() - lastNew > 800)
                break;
            Sleep(50);
        }
        std::vector<PendingObject> objects;
        objects.swap(m_newObjects);
        if (objects.empty())
        {
            restore();
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }

        HRESULT result = S_OK;
        for (const auto& o : objects)
        {
            LOG(L"Capture: object 0x%08X format 0x%04X size %u '%hs'", o.handle, o.format, o.size, o.name.c_str());
            CapturedFile f;
            f.name = o.name;
            f.format = o.format;
            PtpResponse resp;
            hr = m_transport.ExecuteRead(0x1009 /* GetObject */, { o.handle }, f.data, resp);
            if (FAILED(hr) || !resp.ok() || f.data.empty())
                hr = m_transport.ExecuteRead(op::GetObject, { o.handle }, f.data, resp);
            if (SUCCEEDED(hr) && !resp.ok())
                hr = PtpError(resp.code);
            HRESULT thr = Run(op::TransferComplete, { o.handle });
            LOG(L"Capture: download 0x%08X (%zu bytes), transfer complete 0x%08X", hr, f.data.size(), thr);
            if (SUCCEEDED(hr) && !f.data.empty())
                files.push_back(std::move(f));
            else
                result = FAILED(hr) ? hr : E_FAIL;
        }
        restore();
        return files.empty() ? result : S_OK;
    }
}
