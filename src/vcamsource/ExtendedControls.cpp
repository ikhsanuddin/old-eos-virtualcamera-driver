// KSPROPERTYSETID_ExtendedCameraControl: the "modern" camera controls used by Windows Camera and WinRT
// (ExposureControl, IsoSpeedControl, FocusControl, WhiteBalanceControl, ExposureCompensationControl, ZoomControl).
// Asynchronous controls complete by signalling the KSEVENTSETID_ExtendedCameraControl event the client registered.
#include "KsControls.h"
#include "SharedChannel.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <vector>

#ifndef KSCAMERA_EXTENDEDPROP_VERSION
#define KSCAMERA_EXTENDEDPROP_VERSION 1
#endif

using ipc::Control;

namespace
{
    struct Registration
    {
        ULONG id;
        HANDLE handle; // owned by the caller (Frame Server); never closed here
        bool oneShot;
    };
    std::mutex g_eventLock;
    std::vector<Registration> g_events;
    bool g_wbPresetMode = false;
    ULONGLONG g_focusFlags = 0; // last auto/continuous focus flags requested, 0 = default
    ULONGLONG g_focusState = KSCAMERA_EXTENDEDPROP_FOCUSSTATE_UNINITIALIZED;

    void Signal(ULONG id)
    {
        std::lock_guard lock(g_eventLock);
        for (const auto& r : g_events)
            if (r.id == id && r.handle)
                SetEvent(r.handle);
        g_events.erase(std::remove_if(g_events.begin(), g_events.end(), [id](const Registration& r) { return r.id == id && r.oneShot; }),
            g_events.end());
    }

    template <typename Payload>
    struct Ext
    {
        KSCAMERA_EXTENDEDPROP_HEADER header;
        Payload payload;
    };

    template <typename Payload>
    HRESULT Fill(void* data, ULONG dataLength, ULONG* returned, ULONGLONG caps, ULONGLONG flags, const Payload& payload,
        ULONG pinId = KSCAMERA_EXTENDEDPROP_FILTERSCOPE)
    {
        constexpr ULONG size = sizeof(Ext<Payload>);
        if (returned)
            *returned = size;
        if (!data || dataLength < size)
            return HRESULT_FROM_WIN32(ERROR_MORE_DATA);
        auto* out = static_cast<Ext<Payload>*>(data);
        out->header.Version = KSCAMERA_EXTENDEDPROP_VERSION;
        out->header.PinId = pinId;
        out->header.Size = size;
        out->header.Result = 0;
        out->header.Flags = flags;
        out->header.Capability = caps;
        out->payload = payload;
        return S_OK;
    }

    template <typename Payload>
    const Ext<Payload>* Input(const void* data, ULONG dataLength)
    {
        if (!data || dataLength < sizeof(Ext<Payload>))
            return nullptr;
        return static_cast<const Ext<Payload>*>(data);
    }

    KSCAMERA_EXTENDEDPROP_VIDEOPROCSETTING Proc(const ipc::ControlState& st, LONGLONG value, ULONG mode = 0)
    {
        KSCAMERA_EXTENDEDPROP_VIDEOPROCSETTING p{};
        p.Mode = mode;
        p.Min = st.min;
        p.Max = st.max;
        p.Step = st.step;
        p.VideoProc.Value.ll = value;
        return p;
    }

    ULONGLONG ProcFlags(const ipc::ControlState& st)
    {
        return (st.flags & ipc::kFlagAuto) ? KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_AUTO : KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_MANUAL;
    }

    constexpr ULONGLONG kAsync = KSCAMERA_EXTENDEDPROP_CAPS_ASYNCCONTROL;
    constexpr ULONGLONG kAutoManual = KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_AUTO | KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_MANUAL;
    constexpr ULONGLONG kLock = KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_LOCK;
    constexpr LONG kQ16 = 65536;

    void Push(Control c, LONG value, LONG flags)
    {
        SharedChannel& ch = SharedChannel::Instance();
        ipc::ControlState st = ch.GetControl(c);
        LONG v = flags == ipc::kFlagAuto ? st.value : std::clamp(value, st.min, st.max);
        ch.UpdateControl(c, v, flags);
        ch.PushCommand(ipc::CommandType::SetControl, c, v, flags);
    }
}

bool IsExtendedControlSet(const GUID& set)
{
    return IsEqualGUID(set, KSPROPERTYSETID_ExtendedCameraControl) != FALSE;
}

static HRESULT HandleExtendedPropertyImpl(PKSPROPERTY property, LPVOID data, ULONG dataLength, ULONG* returned);

HRESULT HandleExtendedProperty(PKSPROPERTY property, ULONG propertyLength, LPVOID data, ULONG dataLength, ULONG* returned)
{
    HRESULT hr = HandleExtendedPropertyImpl(property, data, dataLength, returned);
    const bool quiet = !(property->Flags & KSPROPERTY_TYPE_SET) &&
        (SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_MORE_DATA));
    if (quiet)
        return hr;
    ULONG pin = propertyLength >= sizeof(KSP_PIN) ? reinterpret_cast<KSP_PIN*>(property)->PinId : 0xFFFFFFFF;
    const auto* hdr = data && dataLength >= sizeof(KSCAMERA_EXTENDEDPROP_HEADER) ? static_cast<const KSCAMERA_EXTENDEDPROP_HEADER*>(data) : nullptr;
    LOG(L"ExtProp id %lu flags 0x%lX propLen %lu pin %ld dataLen %lu -> 0x%08X ret %lu hdrFlags 0x%llX", property->Id, property->Flags,
        propertyLength, static_cast<LONG>(pin), dataLength, hr, returned ? *returned : 0, hdr ? hdr->Flags : 0);
    return hr;
}

static HRESULT HandleExtendedPropertyImpl(PKSPROPERTY property, LPVOID data, ULONG dataLength, ULONG* returned)
{
    if (returned)
        *returned = 0;
    SharedChannel& ch = SharedChannel::Instance();
    const ULONG id = property->Id;
    const bool get = (property->Flags & KSPROPERTY_TYPE_GET) != 0;
    const bool set = (property->Flags & KSPROPERTY_TYPE_SET) != 0;

    if (property->Flags & KSPROPERTY_TYPE_BASICSUPPORT)
    {
        if (!data || dataLength < sizeof(ULONG))
        {
            if (returned)
                *returned = sizeof(ULONG);
            return HRESULT_FROM_WIN32(ERROR_MORE_DATA);
        }
        *static_cast<ULONG*>(data) = property->Id == KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSSTATE ? KSPROPERTY_TYPE_GET
                                                                                                   : KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET;
        if (returned)
            *returned = sizeof(ULONG);
        return S_OK;
    }
    if (!get && !set)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

    switch (id)
    {
    case KSPROPERTY_CAMERACONTROL_EXTENDED_ISO:
    {
        ipc::ControlState st = ch.GetControl(Control::Gain);
        if (get)
        {
            KSCAMERA_EXTENDEDPROP_VALUE v{};
            v.Value.ul = static_cast<ULONG>(st.value);
            ULONGLONG flags = (st.flags & ipc::kFlagAuto) ? KSCAMERA_EXTENDEDPROP_ISO_AUTO : KSCAMERA_EXTENDEDPROP_ISO_MANUAL;
            return Fill(data, dataLength, returned, KSCAMERA_EXTENDEDPROP_ISO_AUTO | KSCAMERA_EXTENDEDPROP_ISO_MANUAL | kAsync, flags, v);
        }
        auto* in = Input<KSCAMERA_EXTENDEDPROP_VALUE>(data, dataLength);
        if (!in)
            return E_INVALIDARG;
        if (in->header.Flags & KSCAMERA_EXTENDEDPROP_ISO_AUTO)
            Push(Control::Gain, st.value, ipc::kFlagAuto);
        else if (in->header.Flags & KSCAMERA_EXTENDEDPROP_ISO_MANUAL)
            Push(Control::Gain, static_cast<LONG>(in->payload.Value.ul), ipc::kFlagManual);
        Signal(id);
        return S_OK;
    }

    case KSPROPERTY_CAMERACONTROL_EXTENDED_ISO_ADVANCED:
    {
        ipc::ControlState st = ch.GetControl(Control::Gain);
        if (get)
        {
            ULONGLONG flags = (st.flags & ipc::kFlagAuto) ? KSCAMERA_EXTENDEDPROP_ISO_AUTO : KSCAMERA_EXTENDEDPROP_ISO_MANUAL;
            return Fill(data, dataLength, returned, KSCAMERA_EXTENDEDPROP_ISO_AUTO | KSCAMERA_EXTENDEDPROP_ISO_MANUAL | kAsync, flags,
                Proc(st, st.value));
        }
        auto* in = Input<KSCAMERA_EXTENDEDPROP_VIDEOPROCSETTING>(data, dataLength);
        if (!in)
            return E_INVALIDARG;
        if (in->header.Flags & KSCAMERA_EXTENDEDPROP_ISO_AUTO)
            Push(Control::Gain, st.value, ipc::kFlagAuto);
        else
            Push(Control::Gain, static_cast<LONG>(in->payload.VideoProc.Value.ul), ipc::kFlagManual);
        Signal(id);
        return S_OK;
    }

    case KSPROPERTY_CAMERACONTROL_EXTENDED_EXPOSUREMODE:
    {
        ipc::ControlState st = ch.GetControl(Control::ExposureTime);
        if (get)
            return Fill(data, dataLength, returned, kAutoManual | kLock | kAsync, ProcFlags(st), Proc(st, st.value));
        auto* in = Input<KSCAMERA_EXTENDEDPROP_VIDEOPROCSETTING>(data, dataLength);
        if (!in)
            return E_INVALIDARG;
        ULONGLONG f = in->header.Flags;
        if (f & KSCAMERA_EXTENDEDPROP_FLAG_CANCELOPERATION)
            ;
        else if ((f & KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_LOCK) || !(f & kAutoManual))
            Push(Control::ExposureTime, st.value, ipc::kFlagManual); // lock = hold the current shutter speed
        else if (f & KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_AUTO)
            Push(Control::ExposureTime, st.value, ipc::kFlagAuto);
        else
        {
            LONGLONG v = std::clamp<LONGLONG>(in->payload.VideoProc.Value.ll, st.min, st.max);
            Push(Control::ExposureTime, static_cast<LONG>(v), ipc::kFlagManual);
        }
        Signal(id);
        return S_OK;
    }

    case KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSMODE:
    {
        ipc::ControlState st = ch.GetControl(Control::Focus);
        const ULONGLONG caps = kAutoManual | kLock | KSCAMERA_EXTENDEDPROP_FOCUS_CONTINUOUS | KSCAMERA_EXTENDEDPROP_FOCUS_RANGE_FULLRANGE |
            kAsync | KSCAMERA_EXTENDEDPROP_CAPS_CANCELLABLE;
        if (get)
        {
            ULONGLONG flags = (st.flags & ipc::kFlagAuto)
                ? (g_focusFlags ? g_focusFlags : KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_AUTO | KSCAMERA_EXTENDEDPROP_FOCUS_RANGE_FULLRANGE)
                : KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_MANUAL;
            return Fill(data, dataLength, returned, caps, flags, Proc(st, st.value));
        }
        auto* in = Input<KSCAMERA_EXTENDEDPROP_VIDEOPROCSETTING>(data, dataLength);
        if (!in)
            return E_INVALIDARG;
        ULONGLONG f = in->header.Flags;
        if (f & KSCAMERA_EXTENDEDPROP_FLAG_CANCELOPERATION)
            ; // AF on the camera cannot be cancelled mid-way; just complete
        else if (f & (KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_AUTO | KSCAMERA_EXTENDEDPROP_FOCUS_CONTINUOUS))
        {
            // The 550D (like other EOS bodies of its era) has no continuous AF in live view; both run a one-shot AF.
            g_focusFlags = f & (KSCAMERA_EXTENDEDPROP_FOCUS_MODE_MASK | KSCAMERA_EXTENDEDPROP_FOCUS_RANGE_MASK) & ~KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_LOCK;
            g_focusState = KSCAMERA_EXTENDEDPROP_FOCUSSTATE_FOCUSED;
            Push(Control::Focus, st.value, ipc::kFlagAuto); // AUTO|LOCK = focus once, then hold
        }
        else if (f & KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_MANUAL)
        {
            g_focusFlags = 0;
            Push(Control::Focus, static_cast<LONG>(in->payload.VideoProc.Value.ul), ipc::kFlagManual);
        }
        Signal(id);
        return S_OK;
    }

    case KSPROPERTY_CAMERACONTROL_EXTENDED_WHITEBALANCEMODE:
    {
        ipc::ControlState st = ch.GetControl(Control::WhiteBalance);
        ipc::ControlState preset = ch.GetControl(Control::WbPreset);
        if (get)
        {
            bool usePreset = g_wbPresetMode && preset.value != 0;
            auto p = Proc(st, usePreset ? preset.value : st.value,
                usePreset ? KSCAMERA_EXTENDEDPROP_WHITEBALANCE_PRESET : KSCAMERA_EXTENDEDPROP_WHITEBALANCE_TEMPERATURE);
            return Fill(data, dataLength, returned, kAutoManual | kLock | kAsync, ProcFlags(st), p);
        }
        auto* in = Input<KSCAMERA_EXTENDEDPROP_VIDEOPROCSETTING>(data, dataLength);
        if (!in)
            return E_INVALIDARG;
        if (in->header.Flags & KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_LOCK)
            Push(Control::WhiteBalance, st.value, ipc::kFlagManual); // hold the current colour temperature
        else if (in->header.Flags & KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_AUTO)
            Push(Control::WhiteBalance, st.value, ipc::kFlagAuto);
        else if (in->payload.Mode == KSCAMERA_EXTENDEDPROP_WHITEBALANCE_PRESET)
        {
            g_wbPresetMode = true;
            Push(Control::WbPreset, static_cast<LONG>(in->payload.VideoProc.Value.ul), ipc::kFlagManual);
        }
        else
        {
            g_wbPresetMode = false;
            Push(Control::WhiteBalance, static_cast<LONG>(in->payload.VideoProc.Value.ul), ipc::kFlagManual);
        }
        Signal(id);
        return S_OK;
    }

    case KSPROPERTY_CAMERACONTROL_EXTENDED_EVCOMPENSATION:
    {
        ipc::ControlState st = ch.GetControl(Control::EvCompensation);
        if (get)
        {
            KSCAMERA_EXTENDEDPROP_EVCOMPENSATION ev{};
            ev.Mode = KSCAMERA_EXTENDEDPROP_EVCOMP_THIRDSTEP;
            ev.Min = st.min;
            ev.Max = st.max;
            ev.Value = st.value;
            return Fill(data, dataLength, returned, KSCAMERA_EXTENDEDPROP_EVCOMP_THIRDSTEP | kAsync, KSCAMERA_EXTENDEDPROP_EVCOMP_THIRDSTEP, ev);
        }
        auto* in = Input<KSCAMERA_EXTENDEDPROP_EVCOMPENSATION>(data, dataLength);
        if (!in)
            return E_INVALIDARG;
        double thirds = in->payload.Value;
        ULONGLONG f = in->header.Flags;
        if (f & KSCAMERA_EXTENDEDPROP_EVCOMP_SIXTHSTEP) thirds = in->payload.Value / 2.0;
        else if (f & KSCAMERA_EXTENDEDPROP_EVCOMP_QUARTERSTEP) thirds = in->payload.Value * 0.75;
        else if (f & KSCAMERA_EXTENDEDPROP_EVCOMP_HALFSTEP) thirds = in->payload.Value * 1.5;
        else if (f & KSCAMERA_EXTENDEDPROP_EVCOMP_FULLSTEP) thirds = in->payload.Value * 3.0;
        Push(Control::EvCompensation, static_cast<LONG>(std::lround(thirds)), ipc::kFlagManual);
        Signal(id);
        return S_OK;
    }

    case KSPROPERTY_CAMERACONTROL_EXTENDED_ZOOM:
    {
        ipc::ControlState st = ch.GetControl(Control::Zoom); // percent
        if (get)
        {
            KSCAMERA_EXTENDEDPROP_VIDEOPROCSETTING p{};
            p.Min = st.min * kQ16 / 100;
            p.Max = st.max * kQ16 / 100;
            p.Step = 1;
            p.VideoProc.Value.ul = static_cast<ULONG>(st.value * kQ16 / 100);
            // Synchronous control: ASYNCCONTROL/CANCELLABLE would make the OS reject it.
            return Fill(data, dataLength, returned, KSCAMERA_EXTENDEDPROP_ZOOM_DIRECT | KSCAMERA_EXTENDEDPROP_ZOOM_SMOOTH,
                KSCAMERA_EXTENDEDPROP_ZOOM_DIRECT, p);
        }
        auto* in = Input<KSCAMERA_EXTENDEDPROP_VIDEOPROCSETTING>(data, dataLength);
        if (!in)
            return E_INVALIDARG;
        LONG percent = static_cast<LONG>(std::lround(static_cast<double>(in->payload.VideoProc.Value.ul) * 100.0 / kQ16));
        Push(Control::Zoom, percent, ipc::kFlagManual);
        return S_OK;
    }

    case KSPROPERTY_CAMERACONTROL_EXTENDED_FLASHMODE:
    {
        // Synchronous. ON pops the built-in flash up for the next photo; AUTO leaves it to the camera's mode.
        ipc::ControlState st = ch.GetControl(Control::Flash);
        if (get)
        {
            KSCAMERA_EXTENDEDPROP_VALUE v{};
            v.Value.ull = 100;
            ULONGLONG flags = st.value == 1 ? KSCAMERA_EXTENDEDPROP_FLASH_ON : st.value == 2 ? KSCAMERA_EXTENDEDPROP_FLASH_AUTO : KSCAMERA_EXTENDEDPROP_FLASH_OFF;
            return Fill(data, dataLength, returned, KSCAMERA_EXTENDEDPROP_FLASH_ON | KSCAMERA_EXTENDEDPROP_FLASH_AUTO, flags, v);
        }
        auto* in = Input<KSCAMERA_EXTENDEDPROP_VALUE>(data, dataLength);
        if (!in)
            return E_INVALIDARG;
        ULONGLONG f = in->header.Flags;
        LONG mode = (f & (KSCAMERA_EXTENDEDPROP_FLASH_ON | KSCAMERA_EXTENDEDPROP_FLASH_ON_ADJUSTABLEPOWER)) ? 1
                  : (f & (KSCAMERA_EXTENDEDPROP_FLASH_AUTO | KSCAMERA_EXTENDEDPROP_FLASH_AUTO_ADJUSTABLEPOWER)) ? 2 : 0;
        Push(Control::Flash, mode, ipc::kFlagManual);
        return S_OK;
    }

    case KSPROPERTY_CAMERACONTROL_EXTENDED_PHOTOMODE:
    {
        // Normal (single) photos only; no photo sequences.
        if (get)
        {
            KSCAMERA_EXTENDEDPROP_PHOTOMODE pm{};
            return Fill(data, dataLength, returned, kAsync, KSCAMERA_EXTENDEDPROP_PHOTOMODE_NORMAL, pm, 1);
        }
        auto* in = Input<KSCAMERA_EXTENDEDPROP_PHOTOMODE>(data, dataLength);
        if (!in)
            return E_INVALIDARG;
        if (in->header.Flags != KSCAMERA_EXTENDEDPROP_PHOTOMODE_NORMAL)
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        Signal(id);
        return S_OK;
    }

    case KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSSTATE:
    {
        if (set)
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED); // read-only
        KSCAMERA_EXTENDEDPROP_VALUE v{};
        return Fill(data, dataLength, returned, 0, g_focusState, v);
    }

    default:
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
}

static HRESULT HandleKsEventImpl(PKSEVENT event, ULONG eventLength, LPVOID data, ULONG dataLength, ULONG* returned);

HRESULT HandleKsEvent(PKSEVENT event, ULONG eventLength, LPVOID data, ULONG dataLength, ULONG* returned)
{
    HRESULT hr = HandleKsEventImpl(event, eventLength, data, dataLength, returned);
    if (SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND))
        return hr;
    wchar_t set[40] = L"-";
    if (event && eventLength >= sizeof(KSEVENT))
        StringFromGUID2(event->Set, set, 40);
    LOG(L"KsEvent set %s id %lu flags 0x%lX evLen %lu dataLen %lu type %lu -> 0x%08X", set, event ? event->Id : 0, event ? event->Flags : 0,
        eventLength, dataLength, data && dataLength >= sizeof(ULONG) ? *static_cast<ULONG*>(data) : 0, hr);
    return hr;
}

static HRESULT HandleKsEventImpl(PKSEVENT event, ULONG eventLength, LPVOID data, ULONG dataLength, ULONG* returned)
{
    if (returned)
        *returned = 0;
    if (!event && eventLength == 0)
    {
        // Disable: data is the KSEVENTDATA passed at enable time.
        if (!data || dataLength < sizeof(KSEVENTDATA))
            return E_INVALIDARG;
        HANDLE h = static_cast<KSEVENTDATA*>(data)->EventHandle.Event;
        std::lock_guard lock(g_eventLock);
        g_events.erase(std::remove_if(g_events.begin(), g_events.end(), [h](const Registration& r) { return r.handle == h; }), g_events.end());
        return S_OK;
    }
    if (!event || eventLength < sizeof(KSEVENT))
        return E_INVALIDARG;
    if (!IsEqualGUID(event->Set, KSEVENTSETID_ExtendedCameraControl))
        return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    if (event->Flags & (KSEVENT_TYPE_ENABLE | KSEVENT_TYPE_ONESHOT))
    {
        if (!data || dataLength < sizeof(KSEVENTDATA))
            return E_INVALIDARG;
        auto* ed = static_cast<KSEVENTDATA*>(data);
        if (ed->NotificationType != KSEVENTF_EVENT_HANDLE || !ed->EventHandle.Event)
            return E_INVALIDARG;
        std::lock_guard lock(g_eventLock);
        g_events.push_back({ event->Id, ed->EventHandle.Event, (event->Flags & KSEVENT_TYPE_ONESHOT) != 0 });
        return S_OK;
    }
    if (event->Flags & KSEVENT_TYPE_BASICSUPPORT)
        return S_OK;
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}
