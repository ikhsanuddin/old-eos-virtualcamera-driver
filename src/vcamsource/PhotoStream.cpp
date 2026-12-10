#include "PhotoStream.h"
#include "SharedChannel.h"

using Microsoft::WRL::ComPtr;

namespace
{
    HRESULT CreatePhotoType(UINT32 width, UINT32 height, IMFMediaType** out)
    {
        ComPtr<IMFMediaType> t;
        RETURN_IF_FAILED(MFCreateMediaType(&t));
        RETURN_IF_FAILED(t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
        RETURN_IF_FAILED(t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_MJPG));
        RETURN_IF_FAILED(t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
        RETURN_IF_FAILED(t->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
        RETURN_IF_FAILED(MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, width, height));
        RETURN_IF_FAILED(MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, 1, 1));
        RETURN_IF_FAILED(MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
        *out = t.Detach();
        return S_OK;
    }

    HRESULT SetPhotoAttributes(IMFAttributes* a, DWORD id)
    {
        RETURN_IF_FAILED(a->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_IMAGE));
        RETURN_IF_FAILED(a->SetUINT32(MF_DEVICESTREAM_STREAM_ID, id));
        RETURN_IF_FAILED(a->SetUINT32(MF_DEVICESTREAM_IMAGE_STREAM, TRUE));
        RETURN_IF_FAILED(a->SetUINT32(MF_DEVICESTREAM_INDEPENDENT_IMAGE_STREAM, TRUE));
        RETURN_IF_FAILED(a->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1));
        RETURN_IF_FAILED(a->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color));
        return S_OK;
    }
}

PhotoStream::~PhotoStream()
{
    StopWorker();
    if (m_stopEvent)
        CloseHandle(m_stopEvent);
    if (m_wakeEvent)
        CloseHandle(m_wakeEvent);
}

HRESULT PhotoStream::Initialize(IMFMediaSource* source, DWORD id)
{
    m_source = source;
    m_id = id;
    m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!m_stopEvent || !m_wakeEvent)
        return HRESULT_FROM_WIN32(GetLastError());

    RETURN_IF_FAILED(MFCreateEventQueue(&m_queue));
    RETURN_IF_FAILED(MFCreateAttributes(&m_attributes, 8));
    RETURN_IF_FAILED(SetPhotoAttributes(m_attributes.Get(), id));

    ComPtr<IMFMediaType> type;
    RETURN_IF_FAILED(CreatePhotoType(ipc::kPhotoWidth, ipc::kPhotoHeight, &type));
    IMFMediaType* raw[] = { type.Get() };
    RETURN_IF_FAILED(MFCreateStreamDescriptor(id, 1, raw, &m_descriptor));
    ComPtr<IMFMediaTypeHandler> handler;
    RETURN_IF_FAILED(m_descriptor->GetMediaTypeHandler(&handler));
    RETURN_IF_FAILED(handler->SetCurrentMediaType(raw[0]));
    RETURN_IF_FAILED(SetPhotoAttributes(m_descriptor.Get(), id));
    return S_OK;
}

bool PhotoStream::IsActive()
{
    std::lock_guard lock(m_lock);
    return m_state == MF_STREAM_STATE_RUNNING;
}

HRESULT PhotoStream::GetAttributes(IMFAttributes** attributes)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_attributes.CopyTo(attributes);
}

HRESULT PhotoStream::Start(IMFMediaType*)
{
    {
        std::lock_guard lock(m_lock);
        RETURN_IF_FAILED(CheckShutdown());
        if (m_state == MF_STREAM_STATE_RUNNING && m_thread)
            return m_queue->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, nullptr); // keep pending requests
    }
    StopWorker();
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    m_state = MF_STREAM_STATE_RUNNING;
    m_tokens.clear();
    ResetEvent(m_stopEvent);
    AddRef();
    m_thread = CreateThread(nullptr, 0, WorkerProc, this, 0, nullptr);
    if (!m_thread)
    {
        Release();
        return HRESULT_FROM_WIN32(GetLastError());
    }
    LOG(L"Photo: stream started");
    return m_queue->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, nullptr);
}

HRESULT PhotoStream::Stop()
{
    StopWorker();
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    bool wasRunning = m_state == MF_STREAM_STATE_RUNNING;
    m_state = MF_STREAM_STATE_STOPPED;
    m_tokens.clear();
    m_pendingTriggers = 0;
    LOG(L"Photo: stream stopped");
    return wasRunning ? m_queue->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr) : S_OK;
}

void PhotoStream::Shutdown()
{
    StopWorker();
    std::lock_guard lock(m_lock);
    if (m_shutdown)
        return;
    m_shutdown = true;
    m_state = MF_STREAM_STATE_STOPPED;
    m_tokens.clear();
    if (m_queue)
        m_queue->Shutdown();
    m_source.Reset();
}

HRESULT PhotoStream::Trigger()
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    // Photos are taken per sample request (see RequestSample); the trigger itself only confirms the mode.
    LOG(L"Photo: video control trigger (%ld pending, stream %ls)", m_pendingTriggers, m_state == MF_STREAM_STATE_RUNNING ? L"running" : L"stopped");
    return S_OK;
}

void PhotoStream::StopWorker()
{
    HANDLE thread = nullptr;
    {
        std::lock_guard lock(m_lock);
        thread = m_thread;
        m_thread = nullptr;
        if (thread && m_stopEvent)
            SetEvent(m_stopEvent);
    }
    if (thread)
    {
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
}

DWORD WINAPI PhotoStream::WorkerProc(void* param)
{
    auto* self = static_cast<PhotoStream*>(param);
    HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    self->Worker();
    if (SUCCEEDED(co))
        CoUninitialize();
    self->Release();
    return 0;
}

void PhotoStream::Worker()
{
    SharedChannel& ch = SharedChannel::Instance();
    HANDLE handles[2] = { m_stopEvent, m_wakeEvent };
    for (;;)
    {
        if (WaitForMultipleObjects(2, handles, FALSE, 500) == WAIT_OBJECT_0)
            return;
        {
            std::lock_guard lock(m_lock);
            if (m_pendingTriggers <= 0)
                continue;
            m_pendingTriggers--;
        }

        // Ask the app for a real shutter release and wait for the JPEG (long exposures + download).
        LONG id = ch.RequestPhoto();
        std::vector<uint8_t> jpeg;
        HRESULT result = E_FAIL;
        bool got = false;
        for (int i = 0; id && i < 1200 && !got; i++) // up to 60 s
        {
            if (WaitForSingleObject(m_stopEvent, 50) == WAIT_OBJECT_0)
                return;
            got = ch.FetchPhoto(id, jpeg, result);
        }
        LOG(L"Photo: request %ld -> %ls, %zu bytes, result 0x%08X", id, got ? L"received" : L"no answer", jpeg.size(), result);
        if (!got || jpeg.empty())
        {
            // Nothing to deliver (app not running, camera gone): fail the capture instead of leaving it hanging.
            std::lock_guard lock(m_lock);
            if (!m_shutdown && m_state == MF_STREAM_STATE_RUNNING)
            {
                if (!m_tokens.empty())
                    m_tokens.pop_front();
                m_queue->QueueEventParamVar(MEError, GUID_NULL, FAILED(result) ? result : MF_E_NOT_AVAILABLE, nullptr);
            }
            continue;
        }

        // Deliver as soon as the pipeline has asked for a sample.
        for (int i = 0; i < 200; i++) // up to 10 s
        {
            {
                std::lock_guard lock(m_lock);
                if (m_state == MF_STREAM_STATE_RUNNING && !m_tokens.empty())
                    break;
            }
            if (WaitForSingleObject(m_stopEvent, 50) == WAIT_OBJECT_0)
                return;
        }
        HRESULT hr = Deliver(jpeg);
        LOG(L"Photo: delivered 0x%08X", hr);
    }
}

HRESULT PhotoStream::Deliver(const std::vector<uint8_t>& jpeg)
{
    ComPtr<IUnknown> token;
    {
        std::lock_guard lock(m_lock);
        if (m_state != MF_STREAM_STATE_RUNNING)
            return MF_E_MEDIA_SOURCE_WRONGSTATE;
        if (!m_tokens.empty())
        {
            token = m_tokens.front();
            m_tokens.pop_front();
        }
    }
    ComPtr<IMFMediaBuffer> buffer;
    RETURN_IF_FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(jpeg.size()), &buffer));
    BYTE* data = nullptr;
    RETURN_IF_FAILED(buffer->Lock(&data, nullptr, nullptr));
    memcpy(data, jpeg.data(), jpeg.size());
    buffer->Unlock();
    RETURN_IF_FAILED(buffer->SetCurrentLength(static_cast<DWORD>(jpeg.size())));
    ComPtr<IMFSample> sample;
    RETURN_IF_FAILED(MFCreateSample(&sample));
    RETURN_IF_FAILED(sample->AddBuffer(buffer.Get()));
    RETURN_IF_FAILED(sample->SetSampleTime(MFGetSystemTime()));
    RETURN_IF_FAILED(sample->SetSampleDuration(10'000'000));
    RETURN_IF_FAILED(sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE));
    if (token)
        RETURN_IF_FAILED(sample->SetUnknown(MFSampleExtension_Token, token.Get()));
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_queue->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get());
}

// ---- IMFMediaEventGenerator ----

IFACEMETHODIMP PhotoStream::GetEvent(DWORD flags, IMFMediaEvent** event)
{
    ComPtr<IMFMediaEventQueue> queue;
    {
        std::lock_guard lock(m_lock);
        RETURN_IF_FAILED(CheckShutdown());
        queue = m_queue;
    }
    return queue->GetEvent(flags, event);
}

IFACEMETHODIMP PhotoStream::BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_queue->BeginGetEvent(callback, state);
}

IFACEMETHODIMP PhotoStream::EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_queue->EndGetEvent(result, event);
}

IFACEMETHODIMP PhotoStream::QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status, const PROPVARIANT* value)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_queue->QueueEventParamVar(type, extendedType, status, value);
}

// ---- IMFMediaStream ----

IFACEMETHODIMP PhotoStream::GetMediaSource(IMFMediaSource** source)
{
    if (!source)
        return E_POINTER;
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_source.CopyTo(source);
}

IFACEMETHODIMP PhotoStream::GetStreamDescriptor(IMFStreamDescriptor** descriptor)
{
    if (!descriptor)
        return E_POINTER;
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_descriptor.CopyTo(descriptor);
}

IFACEMETHODIMP PhotoStream::RequestSample(IUnknown* token)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    if (m_state != MF_STREAM_STATE_RUNNING)
        return MF_E_MEDIA_SOURCE_WRONGSTATE;
    if (m_tokens.size() > 16)
        m_tokens.pop_front();
    m_tokens.emplace_back(token);
    // Frame Server never sends KS_VideoControlFlag_Trigger to a virtual camera: it starts the photo stream and
    // requests one sample per photo (CapturePhotoToStreamAsync, LowLagPhotoCapture.CaptureAsync). So every
    // sample request is a shutter release.
    m_pendingTriggers++;
    SetEvent(m_wakeEvent);
    LOG(L"Photo: sample requested -> shutter (%zu queued, %ld pending)", m_tokens.size(), m_pendingTriggers);
    return S_OK;
}

// ---- IKsControl (pin level) ----

IFACEMETHODIMP PhotoStream::KsProperty(PKSPROPERTY property, ULONG propertyLength, LPVOID data, ULONG dataLength, ULONG* bytesReturned)
{
    if (bytesReturned)
        *bytesReturned = 0;
    if (!property || propertyLength < sizeof(KSPROPERTY))
        return E_INVALIDARG;
    HRESULT hr = HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    if (property->Flags & KSPROPERTY_TYPE_SETSUPPORT)
    {
        if (IsEqualGUID(property->Set, GUID_NULL))
        {
            if (bytesReturned)
                *bytesReturned = sizeof(GUID);
            if (!data || dataLength < sizeof(GUID))
                hr = dataLength == 0 ? HRESULT_FROM_WIN32(ERROR_MORE_DATA) : HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
            else
            {
                *static_cast<GUID*>(data) = PROPSETID_VIDCAP_VIDEOCONTROL;
                hr = S_OK;
            }
        }
        else if (IsEqualGUID(property->Set, PROPSETID_VIDCAP_VIDEOCONTROL))
            hr = S_OK;
    }
    else if (IsEqualGUID(property->Set, PROPSETID_VIDCAP_VIDEOCONTROL))
    {
        const ULONG id = property->Id;
        const ULONG flags = property->Flags;
        if (flags & KSPROPERTY_TYPE_BASICSUPPORT)
            hr = (id == KSPROPERTY_VIDEOCONTROL_CAPS || id == KSPROPERTY_VIDEOCONTROL_MODE) ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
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
                caps->StreamIndex = m_id;
                caps->VideoControlCaps = KS_VideoControlFlag_Trigger | KS_VideoControlFlag_IndependentImagePin;
                hr = S_OK;
            }
        }
        else if (id == KSPROPERTY_VIDEOCONTROL_MODE)
        {
            if (bytesReturned)
                *bytesReturned = sizeof(KSPROPERTY_VIDEOCONTROL_MODE_S);
            if (flags & KSPROPERTY_TYPE_SET)
            {
                // Mode can be in the data buffer (KSPROPERTY_VIDEOCONTROL_MODE_S) or right after the KSPROPERTY.
                LONG mode = 0;
                if (data && dataLength >= sizeof(KSPROPERTY_VIDEOCONTROL_MODE_S))
                    mode = static_cast<const KSPROPERTY_VIDEOCONTROL_MODE_S*>(data)->Mode;
                else if (data && dataLength >= sizeof(LONG))
                    mode = *static_cast<const LONG*>(data);
                else if (propertyLength >= sizeof(KSPROPERTY_VIDEOCONTROL_MODE_S))
                    mode = reinterpret_cast<const KSPROPERTY_VIDEOCONTROL_MODE_S*>(property)->Mode;
                hr = (mode & KS_VideoControlFlag_Trigger) ? Trigger() : S_OK;
                if (bytesReturned)
                    *bytesReturned = 0;
            }
            else if (!data || dataLength < sizeof(KSPROPERTY_VIDEOCONTROL_MODE_S))
                hr = HRESULT_FROM_WIN32(ERROR_MORE_DATA);
            else
            {
                auto* m = static_cast<KSPROPERTY_VIDEOCONTROL_MODE_S*>(data);
                m->Property = *property;
                m->StreamIndex = m_id;
                m->Mode = KS_VideoControlFlag_IndependentImagePin;
                hr = S_OK;
            }
        }
        else
            hr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    wchar_t set[40];
    StringFromGUID2(property->Set, set, 40);
    LOG(L"Photo pin KsProperty %ls id %lu flags 0x%lX propLen %lu dataLen %lu -> 0x%08X", set, property->Id, property->Flags, propertyLength, dataLength, hr);
    return hr;
}

// ---- IMFMediaStream2 ----

IFACEMETHODIMP PhotoStream::SetStreamState(MF_STREAM_STATE state)
{
    MF_STREAM_STATE current;
    {
        std::lock_guard lock(m_lock);
        RETURN_IF_FAILED(CheckShutdown());
        current = m_state;
    }
    if (state == current)
        return S_OK;
    switch (state)
    {
    case MF_STREAM_STATE_RUNNING: return Start(nullptr);
    case MF_STREAM_STATE_STOPPED: return Stop();
    default: return MF_E_INVALID_STATE_TRANSITION;
    }
}

IFACEMETHODIMP PhotoStream::GetStreamState(MF_STREAM_STATE* state)
{
    if (!state)
        return E_POINTER;
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    *state = m_state;
    return S_OK;
}
