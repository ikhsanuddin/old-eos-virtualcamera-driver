#include "KsControls.h"
#include "SharedChannel.h"

namespace
{
    struct Mapping
    {
        bool cameraSet; // true: PROPSETID_VIDCAP_CAMERACONTROL, false: PROPSETID_VIDCAP_VIDEOPROCAMP
        ULONG id;
        ipc::Control control;
    };

    const Mapping kMappings[] = {
        { true, KSPROPERTY_CAMERACONTROL_ZOOM, ipc::Control::Zoom },
        { true, KSPROPERTY_CAMERACONTROL_PAN, ipc::Control::Pan },
        { true, KSPROPERTY_CAMERACONTROL_TILT, ipc::Control::Tilt },
        { true, KSPROPERTY_CAMERACONTROL_EXPOSURE, ipc::Control::Exposure },
        { true, KSPROPERTY_CAMERACONTROL_IRIS, ipc::Control::Iris },
        { true, KSPROPERTY_CAMERACONTROL_FOCUS, ipc::Control::Focus },
        { false, KSPROPERTY_VIDEOPROCAMP_BRIGHTNESS, ipc::Control::Brightness },
        { false, KSPROPERTY_VIDEOPROCAMP_CONTRAST, ipc::Control::Contrast },
        { false, KSPROPERTY_VIDEOPROCAMP_SATURATION, ipc::Control::Saturation },
        { false, KSPROPERTY_VIDEOPROCAMP_WHITEBALANCE, ipc::Control::WhiteBalance },
        { false, KSPROPERTY_VIDEOPROCAMP_GAIN, ipc::Control::Gain },
        { false, KSPROPERTY_VIDEOPROCAMP_BACKLIGHT_COMPENSATION, ipc::Control::Backlight },
    };

    // Same layout as KSPROPERTY_CAMERACONTROL_S and KSPROPERTY_VIDEOPROCAMP_S.
    struct ControlValue
    {
        KSPROPERTY Property;
        LONG Value;
        ULONG Flags;
        ULONG Capabilities;
    };
    static_assert(sizeof(ControlValue) == sizeof(KSPROPERTY_CAMERACONTROL_S));
    static_assert(sizeof(ControlValue) == sizeof(KSPROPERTY_VIDEOPROCAMP_S));

    struct RangeDescription
    {
        KSPROPERTY_DESCRIPTION Description;
        KSPROPERTY_MEMBERSHEADER Header;
        KSPROPERTY_STEPPING_LONG Stepping;
    };

    struct DefaultDescription
    {
        KSPROPERTY_DESCRIPTION Description;
        KSPROPERTY_MEMBERSHEADER Header;
        LONG Default;
    };

    const Mapping* Find(const KSPROPERTY* p)
    {
        bool camera = IsEqualGUID(p->Set, PROPSETID_VIDCAP_CAMERACONTROL) != FALSE;
        bool procamp = IsEqualGUID(p->Set, PROPSETID_VIDCAP_VIDEOPROCAMP) != FALSE;
        if (!camera && !procamp)
            return nullptr;
        for (const auto& m : kMappings)
            if (m.cameraSet == camera && m.id == p->Id)
                return &m;
        return nullptr;
    }

    // KS flag values are identical for both sets (AUTO = 1, MANUAL = 2).
    ULONG ToKsFlags(LONG flags) { return static_cast<ULONG>(flags); }

    HRESULT MoreData(ULONG needed, ULONG* bytesReturned)
    {
        if (bytesReturned)
            *bytesReturned = needed;
        return HRESULT_FROM_WIN32(ERROR_MORE_DATA);
    }

    void FillDescription(KSPROPERTY_DESCRIPTION& d, ULONG accessFlags, ULONG size)
    {
        d.AccessFlags = accessFlags;
        d.DescriptionSize = size;
        d.PropTypeSet.Set = KSPROPTYPESETID_General;
        d.PropTypeSet.Id = VT_I4;
        d.PropTypeSet.Flags = 0;
        d.MembersListCount = 1;
        d.Reserved = 0;
    }

    LONG Clamp(const ipc::ControlState& st, LONG v)
    {
        if (v < st.min) v = st.min;
        if (v > st.max) v = st.max;
        return v;
    }
}

HRESULT HandleKsProperty(PKSPROPERTY property, ULONG propertyLength, LPVOID data, ULONG dataLength, ULONG* bytesReturned)
{
    if (!property || propertyLength < sizeof(KSPROPERTY))
        return E_INVALIDARG;
    if (bytesReturned)
        *bytesReturned = 0;

    const Mapping* m = Find(property);
    if (!m)
    {
        bool knownSet = IsEqualGUID(property->Set, PROPSETID_VIDCAP_CAMERACONTROL) || IsEqualGUID(property->Set, PROPSETID_VIDCAP_VIDEOPROCAMP);
        return HRESULT_FROM_WIN32(knownSet ? ERROR_NOT_FOUND : ERROR_SET_NOT_FOUND);
    }

    SharedChannel& ch = SharedChannel::Instance();
    const ULONG accessFlags = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_DEFAULTVALUES;
    const ULONG flags = property->Flags & ~KSPROPERTY_TYPE_TOPOLOGY;
    ipc::ControlState st = ch.GetControl(m->control);

    if (flags & KSPROPERTY_TYPE_GET)
    {
        if (dataLength < sizeof(ControlValue))
            return MoreData(sizeof(ControlValue), bytesReturned);
        auto* out = static_cast<ControlValue*>(data);
        out->Property = *property;
        out->Value = st.value;
        out->Flags = ToKsFlags(st.flags);
        out->Capabilities = ToKsFlags(st.caps);
        if (bytesReturned)
            *bytesReturned = sizeof(ControlValue);
        return S_OK;
    }

    if (flags & KSPROPERTY_TYPE_SET)
    {
        const ControlValue* in = nullptr;
        if (data && dataLength >= sizeof(ControlValue))
            in = static_cast<const ControlValue*>(data);
        else if (propertyLength >= sizeof(ControlValue))
            in = reinterpret_cast<const ControlValue*>(property);
        if (!in)
            return E_INVALIDARG;
        LONG f = (in->Flags & ipc::kFlagAuto) ? ipc::kFlagAuto : ipc::kFlagManual;
        if (f == ipc::kFlagAuto && !(st.caps & ipc::kFlagAuto))
            f = ipc::kFlagManual;
        LONG v = f == ipc::kFlagAuto ? st.value : Clamp(st, in->Value);
        ch.UpdateControl(m->control, v, f);
        ch.PushCommand(ipc::CommandType::SetControl, m->control, v, f);
        LOG(L"KS set control %u = %ld flags %ld", static_cast<unsigned>(m->control), v, f);
        return S_OK;
    }

    if (flags & KSPROPERTY_TYPE_BASICSUPPORT)
    {
        if (dataLength == 0)
            return MoreData(sizeof(RangeDescription), bytesReturned);
        if (dataLength < sizeof(KSPROPERTY_DESCRIPTION))
        {
            if (dataLength < sizeof(ULONG))
                return MoreData(sizeof(RangeDescription), bytesReturned);
            *static_cast<ULONG*>(data) = accessFlags;
            if (bytesReturned)
                *bytesReturned = sizeof(ULONG);
            return S_OK;
        }
        auto* out = static_cast<RangeDescription*>(data);
        FillDescription(out->Description, accessFlags, sizeof(RangeDescription));
        if (dataLength < sizeof(RangeDescription))
        {
            if (bytesReturned)
                *bytesReturned = sizeof(KSPROPERTY_DESCRIPTION);
            return S_OK;
        }
        out->Header.MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES;
        out->Header.MembersSize = sizeof(KSPROPERTY_STEPPING_LONG);
        out->Header.MembersCount = 1;
        out->Header.Flags = 0;
        out->Stepping.SteppingDelta = static_cast<ULONG>(st.step);
        out->Stepping.Reserved = 0;
        out->Stepping.Bounds.SignedMinimum = st.min;
        out->Stepping.Bounds.SignedMaximum = st.max;
        if (bytesReturned)
            *bytesReturned = sizeof(RangeDescription);
        return S_OK;
    }

    if (flags & KSPROPERTY_TYPE_DEFAULTVALUES)
    {
        if (dataLength == 0)
            return MoreData(sizeof(DefaultDescription), bytesReturned);
        if (dataLength < sizeof(KSPROPERTY_DESCRIPTION))
        {
            if (dataLength < sizeof(ULONG))
                return MoreData(sizeof(DefaultDescription), bytesReturned);
            *static_cast<ULONG*>(data) = accessFlags;
            if (bytesReturned)
                *bytesReturned = sizeof(ULONG);
            return S_OK;
        }
        auto* out = static_cast<DefaultDescription*>(data);
        FillDescription(out->Description, accessFlags, sizeof(DefaultDescription));
        if (dataLength < sizeof(DefaultDescription))
        {
            if (bytesReturned)
                *bytesReturned = sizeof(KSPROPERTY_DESCRIPTION);
            return S_OK;
        }
        out->Header.MembersFlags = KSPROPERTY_MEMBER_VALUES;
        out->Header.MembersSize = sizeof(LONG);
        out->Header.MembersCount = 1;
        out->Header.Flags = KSPROPERTY_MEMBER_FLAG_DEFAULT;
        out->Default = st.def;
        if (bytesReturned)
            *bytesReturned = sizeof(DefaultDescription);
        return S_OK;
    }

    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}
