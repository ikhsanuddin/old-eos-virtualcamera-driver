#include "MediaSource.h"
#include "KsControls.h"
#include "SharedChannel.h"

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;

HRESULT MediaSource::Initialize(IMFAttributes* activatorAttributes)
{
    RETURN_IF_FAILED(MFCreateAttributes(&m_attributes, 8));
    if (activatorAttributes)
        activatorAttributes->CopyAllItems(m_attributes.Get());

    // Create the shared section now. Frame Server (LocalService) loads the source as soon as the virtual camera is
    // registered, and only it may create Global\ objects. That lets an unelevated app attach and publish the camera's
    // control ranges before the first client queries them. In the app's own process this just fails quietly.
    SharedChannel::Instance().Get();

    // Switches for troubleshooting (HKLM\SOFTWARE\Canon Old EOS Camera Driver, DWORD 1 = on).
    auto flag = [](const wchar_t* name) {
        DWORD value = 0, size = sizeof(value);
        return RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Canon Old EOS Camera Driver", name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS && value != 0;
    };
    const bool noPhoto = flag(L"NoPhotoStream");
    const bool noProfile = flag(L"NoProfile");

    // One legacy profile covering every format we expose (all are <= 30 fps).
    ComPtr<IMFSensorProfileCollection> profiles;
    ComPtr<IMFSensorProfile> profile;
    if (!noProfile &&
        SUCCEEDED(MFCreateSensorProfileCollection(&profiles)) &&
        SUCCEEDED(MFCreateSensorProfile(KSCAMERAPROFILE_Legacy, 0, nullptr, &profile)) &&
        SUCCEEDED(profile->AddProfileFilter(0, L"((RES==;FRT<=30,1;SUT==))")) &&
        (noPhoto || SUCCEEDED(profile->AddProfileFilter(1, L"((RES==;FRT<=30,1;SUT==))"))) &&
        SUCCEEDED(profiles->AddProfile(profile.Get())))
    {
        m_attributes->SetUnknown(MF_DEVICEMFT_SENSORPROFILE_COLLECTION, profiles.Get());
    }

    RETURN_IF_FAILED(MFCreateEventQueue(&m_queue));

    m_stream = Make<MediaStream>();
    if (!m_stream)
        return E_OUTOFMEMORY;
    RETURN_IF_FAILED(m_stream->Initialize(this, 0));
    if (!noPhoto)
    {
        m_photo = Make<PhotoStream>();
        if (!m_photo)
            return E_OUTOFMEMORY;
        RETURN_IF_FAILED(m_photo->Initialize(this, 1));
    }

    IMFStreamDescriptor* streams[] = { m_stream->Descriptor(), m_photo ? m_photo->Descriptor() : nullptr };
    RETURN_IF_FAILED(MFCreatePresentationDescriptor(m_photo ? 2 : 1, streams, &m_descriptor));
    RETURN_IF_FAILED(m_descriptor->SelectStream(0));
    if (m_photo)
        RETURN_IF_FAILED(m_descriptor->DeselectStream(1)); // the photo stream is opt-in
    LOG(L"Source: initialized (photo stream %ls, profile %ls)", m_photo ? L"on" : L"off", noProfile ? L"off" : L"on");
    return S_OK;
}

// ---- IMFMediaEventGenerator ----

IFACEMETHODIMP MediaSource::GetEvent(DWORD flags, IMFMediaEvent** event)
{
    ComPtr<IMFMediaEventQueue> queue;
    {
        std::lock_guard lock(m_lock);
        RETURN_IF_FAILED(CheckShutdown());
        queue = m_queue;
    }
    return queue->GetEvent(flags, event);
}

IFACEMETHODIMP MediaSource::BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_queue->BeginGetEvent(callback, state);
}

IFACEMETHODIMP MediaSource::EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_queue->EndGetEvent(result, event);
}

IFACEMETHODIMP MediaSource::QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status, const PROPVARIANT* value)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_queue->QueueEventParamVar(type, extendedType, status, value);
}

// ---- IMFMediaSource ----

IFACEMETHODIMP MediaSource::GetCharacteristics(DWORD* characteristics)
{
    if (!characteristics)
        return E_POINTER;
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    *characteristics = MFMEDIASOURCE_IS_LIVE;
    return S_OK;
}

IFACEMETHODIMP MediaSource::CreatePresentationDescriptor(IMFPresentationDescriptor** descriptor)
{
    if (!descriptor)
        return E_POINTER;
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_descriptor->Clone(descriptor);
}

IFACEMETHODIMP MediaSource::Start(IMFPresentationDescriptor* descriptor, const GUID* timeFormat, const PROPVARIANT* startPosition)
{
    if (!descriptor || !startPosition)
        return E_INVALIDARG;
    if (timeFormat && *timeFormat != GUID_NULL)
        return MF_E_UNSUPPORTED_TIME_FORMAT;

    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());

    DWORD count = 0;
    RETURN_IF_FAILED(descriptor->GetStreamDescriptorCount(&count));
    for (DWORD i = 0; i < count; i++)
    {
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> sd;
        RETURN_IF_FAILED(descriptor->GetStreamDescriptorByIndex(i, &selected, &sd));
        DWORD id = 0;
        RETURN_IF_FAILED(sd->GetStreamIdentifier(&id));
        if (id > 1 || (id == 1 && !m_photo))
            return MF_E_INVALIDSTREAMNUMBER;

        if (selected)
        {
            ComPtr<IMFMediaTypeHandler> handler;
            ComPtr<IMFMediaType> type;
            RETURN_IF_FAILED(sd->GetMediaTypeHandler(&handler));
            RETURN_IF_FAILED(handler->GetCurrentMediaType(&type));

            RETURN_IF_FAILED(m_descriptor->SelectStream(i));
            if (id == 0)
            {
                bool wasActive = m_stream->IsActive();
                RETURN_IF_FAILED(m_queue->QueueEventParamUnk(wasActive ? MEUpdatedStream : MENewStream, GUID_NULL, S_OK,
                    static_cast<IMFMediaStream*>(m_stream.Get())));
                RETURN_IF_FAILED(m_stream->Start(type.Get()));
            }
            else
            {
                bool wasActive = m_photo->IsActive();
                RETURN_IF_FAILED(m_queue->QueueEventParamUnk(wasActive ? MEUpdatedStream : MENewStream, GUID_NULL, S_OK,
                    static_cast<IMFMediaStream*>(m_photo.Get())));
                RETURN_IF_FAILED(m_photo->Start(type.Get()));
            }
        }
        else
        {
            if (id == 0 && m_stream->IsActive())
                RETURN_IF_FAILED(m_stream->Stop());
            if (id == 1 && m_photo && m_photo->IsActive())
                RETURN_IF_FAILED(m_photo->Stop());
            m_descriptor->DeselectStream(i);
        }
    }

    PROPVARIANT time;
    PropVariantInit(&time);
    time.vt = VT_I8;
    time.hVal.QuadPart = MFGetSystemTime();
    HRESULT hr = m_queue->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &time);
    PropVariantClear(&time);
    LOG(L"Source: started");
    return hr;
}

IFACEMETHODIMP MediaSource::Stop()
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    if (m_stream->IsActive())
        RETURN_IF_FAILED(m_stream->Stop());
    if (m_photo && m_photo->IsActive())
        RETURN_IF_FAILED(m_photo->Stop());
    LOG(L"Source: stopped");
    return m_queue->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, nullptr);
}

IFACEMETHODIMP MediaSource::Pause()
{
    return MF_E_INVALID_STATE_TRANSITION;
}

IFACEMETHODIMP MediaSource::Shutdown()
{
    ComPtr<MediaStream> stream;
    ComPtr<PhotoStream> photo;
    {
        std::lock_guard lock(m_lock);
        if (m_shutdown)
            return S_OK;
        m_shutdown = true;
        stream = m_stream;
        m_stream.Reset();
        photo = m_photo;
        m_photo.Reset();
        if (m_queue)
            m_queue->Shutdown();
        m_descriptor.Reset();
    }
    if (stream)
        stream->Shutdown();
    if (photo)
        photo->Shutdown();
    LOG(L"Source: shut down");
    return S_OK;
}

// ---- IMFMediaSourceEx ----

IFACEMETHODIMP MediaSource::GetSourceAttributes(IMFAttributes** attributes)
{
    if (!attributes)
        return E_POINTER;
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_attributes.CopyTo(attributes);
}

IFACEMETHODIMP MediaSource::GetStreamAttributes(DWORD streamId, IMFAttributes** attributes)
{
    if (!attributes)
        return E_POINTER;
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    if (streamId == 0)
        return m_stream->GetAttributes(attributes);
    if (streamId == 1 && m_photo)
        return m_photo->GetAttributes(attributes);
    return MF_E_INVALIDSTREAMNUMBER;
}

IFACEMETHODIMP MediaSource::SetD3DManager(IUnknown*)
{
    // Frames are produced in system memory; Frame Server uploads them as needed.
    std::lock_guard lock(m_lock);
    return CheckShutdown();
}

// ---- IMFGetService ----

IFACEMETHODIMP MediaSource::GetService(REFGUID, REFIID, LPVOID* object)
{
    if (object)
        *object = nullptr;
    return MF_E_UNSUPPORTED_SERVICE;
}

// ---- IKsControl ----

IFACEMETHODIMP MediaSource::KsProperty(PKSPROPERTY property, ULONG propertyLength, LPVOID data, ULONG dataLength, ULONG* bytesReturned)
{
    {
        std::lock_guard lock(m_lock);
        RETURN_IF_FAILED(CheckShutdown());
    }
    if (!property || propertyLength < sizeof(KSPROPERTY))
        return E_INVALIDARG;

    // Property-set enumeration (Set = GUID_NULL, KSPROPERTY_TYPE_SETSUPPORT): the pipeline only uses sets listed here.
    static const GUID kSets[] = { PROPSETID_VIDCAP_VIDEOPROCAMP, PROPSETID_VIDCAP_CAMERACONTROL,
        KSPROPERTYSETID_ExtendedCameraControl, PROPSETID_VIDCAP_VIDEOCONTROL };
    if (property->Flags & KSPROPERTY_TYPE_SETSUPPORT)
    {
        if (bytesReturned)
            *bytesReturned = 0;
        if (IsEqualGUID(property->Set, GUID_NULL))
        {
            if (bytesReturned)
                *bytesReturned = sizeof(kSets);
            if (!data || dataLength < sizeof(kSets))
                return dataLength == 0 ? HRESULT_FROM_WIN32(ERROR_MORE_DATA) : HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
            memcpy(data, kSets, sizeof(kSets));
            LOG(L"KsProperty: listed %zu property sets", std::size(kSets));
            return S_OK;
        }
        for (const GUID& g : kSets)
            if (IsEqualGUID(property->Set, g))
                return S_OK;
        return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    }

    if (IsExtendedControlSet(property->Set))
        return HandleExtendedProperty(property, propertyLength, data, dataLength, bytesReturned);
    if (IsEqualGUID(property->Set, PROPSETID_VIDCAP_VIDEOCONTROL))
        return HandleVideoControl(property, propertyLength, data, dataLength, bytesReturned);
    HRESULT hr = HandleKsProperty(property, propertyLength, data, dataLength, bytesReturned);
    if (hr == HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND))
    {
        wchar_t set[40];
        StringFromGUID2(property->Set, set, 40);
        LOG(L"KsProperty: unknown set %ls id %lu flags 0x%lX", set, property->Id, property->Flags);
    }
    return hr;
}

IFACEMETHODIMP MediaSource::KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG*)
{
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

IFACEMETHODIMP MediaSource::KsEvent(PKSEVENT event, ULONG eventLength, LPVOID data, ULONG dataLength, ULONG* bytesReturned)
{
    {
        std::lock_guard lock(m_lock);
        RETURN_IF_FAILED(CheckShutdown());
    }
    return HandleKsEvent(event, eventLength, data, dataLength, bytesReturned);
}

// PROPSETID_VIDCAP_VIDEOCONTROL: the photo trigger for the independent image stream (id 1).
HRESULT MediaSource::HandleVideoControl(PKSPROPERTY property, ULONG propertyLength, LPVOID data, ULONG dataLength, ULONG* bytesReturned)
{
    if (bytesReturned)
        *bytesReturned = 0;
    const ULONG id = property->Id;
    const ULONG flags = property->Flags;
    ULONG stream = 0;
    if (propertyLength >= sizeof(KSPROPERTY) + sizeof(ULONG))
        stream = reinterpret_cast<const KSPROPERTY_VIDEOCONTROL_MODE_S*>(property)->StreamIndex;
    else if (data && dataLength >= sizeof(KSPROPERTY) + sizeof(ULONG))
        stream = static_cast<const KSPROPERTY_VIDEOCONTROL_MODE_S*>(data)->StreamIndex;

    HRESULT hr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (flags & KSPROPERTY_TYPE_BASICSUPPORT)
    {
        hr = (id == KSPROPERTY_VIDEOCONTROL_CAPS || id == KSPROPERTY_VIDEOCONTROL_MODE) ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        if (SUCCEEDED(hr) && data && dataLength >= sizeof(ULONG))
        {
            *static_cast<ULONG*>(data) = id == KSPROPERTY_VIDEOCONTROL_CAPS ? KSPROPERTY_TYPE_GET : KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET;
            if (bytesReturned)
                *bytesReturned = sizeof(ULONG);
        }
    }
    else if (id == KSPROPERTY_VIDEOCONTROL_CAPS && (flags & KSPROPERTY_TYPE_GET))
    {
        if (bytesReturned)
            *bytesReturned = sizeof(KSPROPERTY_VIDEOCONTROL_CAPS_S);
        if (!data || dataLength < sizeof(KSPROPERTY_VIDEOCONTROL_CAPS_S))
            hr = HRESULT_FROM_WIN32(ERROR_MORE_DATA);
        else
        {
            auto* caps = static_cast<KSPROPERTY_VIDEOCONTROL_CAPS_S*>(data);
            caps->Property = *property;
            caps->StreamIndex = stream;
            caps->VideoControlCaps = stream == 1 ? (KS_VideoControlFlag_Trigger | KS_VideoControlFlag_IndependentImagePin) : 0;
            hr = S_OK;
        }
    }
    else if (id == KSPROPERTY_VIDEOCONTROL_MODE)
    {
        if (bytesReturned)
            *bytesReturned = sizeof(KSPROPERTY_VIDEOCONTROL_MODE_S);
        if (!data || dataLength < sizeof(KSPROPERTY_VIDEOCONTROL_MODE_S))
            hr = HRESULT_FROM_WIN32(ERROR_MORE_DATA);
        else if (flags & KSPROPERTY_TYPE_GET)
        {
            auto* mode = static_cast<KSPROPERTY_VIDEOCONTROL_MODE_S*>(data);
            mode->Property = *property;
            mode->StreamIndex = stream;
            mode->Mode = stream == 1 ? KS_VideoControlFlag_IndependentImagePin : 0;
            hr = S_OK;
        }
        else if (flags & KSPROPERTY_TYPE_SET)
        {
            const auto* mode = static_cast<const KSPROPERTY_VIDEOCONTROL_MODE_S*>(data);
            ComPtr<PhotoStream> photo;
            {
                std::lock_guard lock(m_lock);
                RETURN_IF_FAILED(CheckShutdown());
                photo = m_photo;
            }
            hr = S_OK;
            if ((mode->Mode & KS_VideoControlFlag_Trigger) && mode->StreamIndex == 1 && photo)
                hr = photo->Trigger();
            if (bytesReturned)
                *bytesReturned = 0;
        }
    }
    LOG(L"VideoControl id %lu flags 0x%lX stream %lu dataLen %lu -> 0x%08X", id, flags, stream, dataLength, hr);
    return hr;
}
