#include "MediaStream.h"
#include "SharedChannel.h"

using Microsoft::WRL::ComPtr;

namespace
{
    const VideoFormat kFormats[] = {
        { MFVideoFormat_NV12, 1280, 720 },
        { MFVideoFormat_NV12, 1920, 1080 },
        { MFVideoFormat_NV12, 960, 540 },
        { MFVideoFormat_NV12, 640, 360 },
        { MFVideoFormat_NV12, 640, 480 },
        { MFVideoFormat_YUY2, 1280, 720 },
        { MFVideoFormat_YUY2, 640, 480 },
        { MFVideoFormat_RGB32, 1280, 720 },
        { MFVideoFormat_RGB32, 640, 360 },
    };

    HRESULT CreateVideoType(const VideoFormat& f, IMFMediaType** out)
    {
        ComPtr<IMFMediaType> t;
        RETURN_IF_FAILED(MFCreateMediaType(&t));
        RETURN_IF_FAILED(t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
        RETURN_IF_FAILED(t->SetGUID(MF_MT_SUBTYPE, f.subtype));
        RETURN_IF_FAILED(t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
        RETURN_IF_FAILED(t->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
        RETURN_IF_FAILED(t->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE));
        RETURN_IF_FAILED(MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, f.width, f.height));
        RETURN_IF_FAILED(MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, kFps, 1));
        RETURN_IF_FAILED(MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
        const DWORD bytes = FrameRenderer::FrameBytes(f.subtype, f.width, f.height);
        RETURN_IF_FAILED(t->SetUINT32(MF_MT_SAMPLE_SIZE, bytes));
        RETURN_IF_FAILED(t->SetUINT32(MF_MT_AVG_BITRATE, bytes * 8 * kFps));
        LONG stride = f.subtype == MFVideoFormat_RGB32 ? static_cast<LONG>(f.width * 4)
                    : f.subtype == MFVideoFormat_YUY2 ? static_cast<LONG>(f.width * 2)
                    : static_cast<LONG>(f.width);
        RETURN_IF_FAILED(t->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(stride)));
        if (f.subtype != MFVideoFormat_RGB32)
        {
            RETURN_IF_FAILED(t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601));
            RETURN_IF_FAILED(t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235));
        }
        *out = t.Detach();
        return S_OK;
    }

    HRESULT SetStreamAttributes(IMFAttributes* a, DWORD id)
    {
        RETURN_IF_FAILED(a->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE));
        RETURN_IF_FAILED(a->SetUINT32(MF_DEVICESTREAM_STREAM_ID, id));
        RETURN_IF_FAILED(a->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1));
        RETURN_IF_FAILED(a->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color));
        return S_OK;
    }
}

MediaStream::~MediaStream()
{
    StopWorker();
    if (m_stopEvent)
        CloseHandle(m_stopEvent);
}

HRESULT MediaStream::Initialize(IMFMediaSource* source, DWORD id)
{
    m_source = source;
    m_id = id;
    m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_stopEvent)
        return HRESULT_FROM_WIN32(GetLastError());

    RETURN_IF_FAILED(MFCreateEventQueue(&m_queue));
    RETURN_IF_FAILED(MFCreateAttributes(&m_attributes, 8));
    RETURN_IF_FAILED(SetStreamAttributes(m_attributes.Get(), id));

    constexpr DWORD count = static_cast<DWORD>(_countof(kFormats));
    ComPtr<IMFMediaType> types[count];
    IMFMediaType* raw[count];
    for (DWORD i = 0; i < count; i++)
    {
        RETURN_IF_FAILED(CreateVideoType(kFormats[i], &types[i]));
        raw[i] = types[i].Get();
    }
    RETURN_IF_FAILED(MFCreateStreamDescriptor(id, count, raw, &m_descriptor));
    ComPtr<IMFMediaTypeHandler> handler;
    RETURN_IF_FAILED(m_descriptor->GetMediaTypeHandler(&handler));
    RETURN_IF_FAILED(handler->SetCurrentMediaType(raw[0]));
    RETURN_IF_FAILED(SetStreamAttributes(m_descriptor.Get(), id));

    if (FAILED(MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(&m_allocator))))
        m_allocator.Reset();
    return S_OK;
}

bool MediaStream::IsActive()
{
    std::lock_guard lock(m_lock);
    return m_state == MF_STREAM_STATE_RUNNING;
}

HRESULT MediaStream::GetAttributes(IMFAttributes** attributes)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_attributes.CopyTo(attributes);
}

HRESULT MediaStream::Start(IMFMediaType* type)
{
    {
        // The source restarts every selected stream when another stream joins (e.g. the photo stream). A running
        // stream with an unchanged format keeps going: restarting it would drop the sample requests the pipeline
        // already made and starve the preview.
        std::lock_guard lock(m_lock);
        RETURN_IF_FAILED(CheckShutdown());
        if (m_state == MF_STREAM_STATE_RUNNING && m_thread)
        {
            ComPtr<IMFMediaType> current = type;
            if (!current)
            {
                ComPtr<IMFMediaTypeHandler> handler;
                RETURN_IF_FAILED(m_descriptor->GetMediaTypeHandler(&handler));
                RETURN_IF_FAILED(handler->GetCurrentMediaType(&current));
            }
            GUID subtype{};
            UINT32 w = 0, h = 0, num = kFps, den = 1;
            current->GetGUID(MF_MT_SUBTYPE, &subtype);
            MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &w, &h);
            MFGetAttributeRatio(current.Get(), MF_MT_FRAME_RATE, &num, &den);
            if (num && den && subtype == m_subtype && w == m_width && h == m_height &&
                m_period == static_cast<LONGLONG>(10'000'000) * den / num)
            {
                LOG(L"Stream: already running %ux%u, kept", w, h);
                return m_queue->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, nullptr);
            }
        }
    }
    StopWorker();

    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());

    ComPtr<IMFMediaType> current = type;
    if (!current)
    {
        ComPtr<IMFMediaTypeHandler> handler;
        RETURN_IF_FAILED(m_descriptor->GetMediaTypeHandler(&handler));
        RETURN_IF_FAILED(handler->GetCurrentMediaType(&current));
    }
    GUID subtype{};
    UINT32 w = 0, h = 0, num = kFps, den = 1;
    RETURN_IF_FAILED(current->GetGUID(MF_MT_SUBTYPE, &subtype));
    RETURN_IF_FAILED(MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &w, &h));
    MFGetAttributeRatio(current.Get(), MF_MT_FRAME_RATE, &num, &den);
    if (num == 0 || den == 0)
    {
        num = kFps;
        den = 1;
    }
    m_subtype = subtype;
    m_width = w;
    m_height = h;
    m_period = static_cast<LONGLONG>(10'000'000) * den / num;
    m_renderer.SetFormat(subtype, w, h);

    m_allocatorReady = false;
    if (m_allocator)
    {
        m_allocator->UninitializeSampleAllocator();
        HRESULT hr = m_allocator->InitializeSampleAllocator(10, current.Get());
        m_allocatorReady = SUCCEEDED(hr);
        if (FAILED(hr))
            LOG(L"Stream: InitializeSampleAllocator failed 0x%08X, using plain samples", hr);
    }

    m_state = MF_STREAM_STATE_RUNNING;
    m_tokens.clear();
    if (!m_counted)
    {
        SharedChannel::Instance().StreamStarted(w, h, num / den);
        m_counted = true;
    }

    ResetEvent(m_stopEvent);
    AddRef();
    m_thread = CreateThread(nullptr, 0, WorkerProc, this, 0, nullptr);
    if (!m_thread)
    {
        Release();
        return HRESULT_FROM_WIN32(GetLastError());
    }

    LOG(L"Stream: start %ux%u %ls %u/%u fps", w, h,
        subtype == MFVideoFormat_NV12 ? L"NV12" : subtype == MFVideoFormat_YUY2 ? L"YUY2" : subtype == MFVideoFormat_RGB32 ? L"RGB32" : L"?",
        num, den);
    return m_queue->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, nullptr);
}

HRESULT MediaStream::Stop()
{
    StopWorker();

    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    bool wasRunning = m_state == MF_STREAM_STATE_RUNNING;
    m_state = MF_STREAM_STATE_STOPPED;
    m_tokens.clear();
    if (m_counted)
    {
        SharedChannel::Instance().StreamStopped();
        m_counted = false;
    }
    LOG(L"Stream: stop (%lu samples delivered)", m_delivered);
    return wasRunning ? m_queue->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr) : S_OK;
}

void MediaStream::Shutdown()
{
    StopWorker();

    std::lock_guard lock(m_lock);
    if (m_shutdown)
        return;
    m_shutdown = true;
    m_state = MF_STREAM_STATE_STOPPED;
    m_tokens.clear();
    if (m_counted)
    {
        SharedChannel::Instance().StreamStopped();
        m_counted = false;
    }
    if (m_queue)
        m_queue->Shutdown();
    if (m_allocator)
        m_allocator->UninitializeSampleAllocator();
    m_allocator.Reset();
    m_source.Reset();
}

void MediaStream::StopWorker()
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

DWORD WINAPI MediaStream::WorkerProc(void* param)
{
    auto* self = static_cast<MediaStream*>(param);
    HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    self->Worker();
    if (SUCCEEDED(co))
        CoUninitialize();
    self->Release();
    return 0;
}

void MediaStream::Worker()
{
    SharedChannel& ch = SharedChannel::Instance();
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer)
        timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);

    LONGLONG last = 0;
    bool pendingNew = false;
    ULONGLONG lastBeat = 0;
    ULONG failures = 0;
    for (;;)
    {
        LARGE_INTEGER due;
        due.QuadPart = -40'000; // 4 ms
        if (timer)
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
        HANDLE handles[2] = { m_stopEvent, timer };
        DWORD w = timer ? WaitForMultipleObjects(2, handles, FALSE, 100) : WaitForSingleObject(m_stopEvent, 4);
        if (w == WAIT_OBJECT_0)
            break;

        ULONGLONG tick = GetTickCount64();
        if (tick - lastBeat >= 250)
        {
            ch.Heartbeat();
            lastBeat = tick;
        }

        if (m_renderer.Poll())
            pendingNew = true;
        LONGLONG now = MFGetSystemTime();
        LONGLONG since = now - last;
        bool deliver = m_renderer.Live()
            ? ((pendingNew && since >= m_period / 2) || since >= 3 * m_period)
            : since >= m_period;
        if (!deliver)
            continue;

        ComPtr<IUnknown> token;
        {
            std::lock_guard lock(m_lock);
            if (m_state != MF_STREAM_STATE_RUNNING || m_tokens.empty())
                continue;
            token = m_tokens.front();
            m_tokens.pop_front();
        }

        HRESULT hr = Deliver(token.Get(), now);
        if (SUCCEEDED(hr))
        {
            last = now;
            pendingNew = false;
            failures = 0;
        }
        else
        {
            std::lock_guard lock(m_lock);
            m_tokens.push_front(token);
            if (hr != MF_E_SAMPLEALLOCATOR_EMPTY && failures++ < 5)
                LOG(L"Stream: deliver failed 0x%08X", hr);
        }
    }
    if (timer)
    {
        CancelWaitableTimer(timer);
        CloseHandle(timer);
    }
}

HRESULT MediaStream::Deliver(IUnknown* token, LONGLONG time)
{
    ComPtr<IMFSample> sample;
    HRESULT hr = m_allocatorReady ? m_allocator->AllocateSample(&sample) : E_FAIL;
    if (hr == MF_E_SAMPLEALLOCATOR_EMPTY)
        return hr;
    if (FAILED(hr))
    {
        DWORD fourcc = m_subtype.Data1;
        ComPtr<IMFMediaBuffer> buffer;
        RETURN_IF_FAILED(MFCreate2DMediaBuffer(m_width, m_height, fourcc, FALSE, &buffer));
        RETURN_IF_FAILED(MFCreateSample(&sample));
        RETURN_IF_FAILED(sample->AddBuffer(buffer.Get()));
    }

    ComPtr<IMFMediaBuffer> buffer;
    RETURN_IF_FAILED(sample->GetBufferByIndex(0, &buffer));
    ComPtr<IMF2DBuffer2> buffer2d;
    if (SUCCEEDED(buffer.As(&buffer2d)))
    {
        BYTE* scan0 = nullptr;
        BYTE* start = nullptr;
        LONG pitch = 0;
        DWORD length = 0;
        RETURN_IF_FAILED(buffer2d->Lock2DSize(MF2DBuffer_LockFlags_Write, &scan0, &pitch, &start, &length));
        DWORD capacity = static_cast<DWORD>(length - (scan0 - start));
        hr = m_renderer.Render(scan0, pitch, capacity);
        buffer2d->Unlock2D();
        RETURN_IF_FAILED(hr);
    }
    else
    {
        BYTE* data = nullptr;
        DWORD maxLength = 0;
        RETURN_IF_FAILED(buffer->Lock(&data, &maxLength, nullptr));
        LONG pitch = m_subtype == MFVideoFormat_RGB32 ? static_cast<LONG>(m_width * 4)
                   : m_subtype == MFVideoFormat_YUY2 ? static_cast<LONG>(m_width * 2)
                   : static_cast<LONG>(m_width);
        hr = m_renderer.Render(data, pitch, maxLength);
        buffer->Unlock();
        RETURN_IF_FAILED(hr);
        RETURN_IF_FAILED(buffer->SetCurrentLength(FrameRenderer::FrameBytes(m_subtype, m_width, m_height)));
    }

    RETURN_IF_FAILED(sample->SetSampleTime(time));
    RETURN_IF_FAILED(sample->SetSampleDuration(m_period));
    if (token)
        RETURN_IF_FAILED(sample->SetUnknown(MFSampleExtension_Token, token));
    RETURN_IF_FAILED(m_queue->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get()));
    if (m_delivered++ == 0)
        LOG(L"Stream: first sample delivered (%ls)", m_renderer.Live() ? L"camera" : L"placeholder");
    return S_OK;
}

// ---- IMFMediaEventGenerator ----

IFACEMETHODIMP MediaStream::GetEvent(DWORD flags, IMFMediaEvent** event)
{
    ComPtr<IMFMediaEventQueue> queue;
    {
        std::lock_guard lock(m_lock);
        RETURN_IF_FAILED(CheckShutdown());
        queue = m_queue;
    }
    return queue->GetEvent(flags, event);
}

IFACEMETHODIMP MediaStream::BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_queue->BeginGetEvent(callback, state);
}

IFACEMETHODIMP MediaStream::EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_queue->EndGetEvent(result, event);
}

IFACEMETHODIMP MediaStream::QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status, const PROPVARIANT* value)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_queue->QueueEventParamVar(type, extendedType, status, value);
}

// ---- IMFMediaStream ----

IFACEMETHODIMP MediaStream::GetMediaSource(IMFMediaSource** source)
{
    if (!source)
        return E_POINTER;
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_source.CopyTo(source);
}

IFACEMETHODIMP MediaStream::GetStreamDescriptor(IMFStreamDescriptor** descriptor)
{
    if (!descriptor)
        return E_POINTER;
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return m_descriptor.CopyTo(descriptor);
}

IFACEMETHODIMP MediaStream::RequestSample(IUnknown* token)
{
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    if (m_state != MF_STREAM_STATE_RUNNING)
        return MF_E_MEDIA_SOURCE_WRONGSTATE;
    if (m_tokens.size() > 64)
        m_tokens.pop_front();
    m_tokens.emplace_back(token);
    return S_OK;
}

// ---- IMFMediaStream2 ----

IFACEMETHODIMP MediaStream::SetStreamState(MF_STREAM_STATE state)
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

IFACEMETHODIMP MediaStream::GetStreamState(MF_STREAM_STATE* state)
{
    if (!state)
        return E_POINTER;
    std::lock_guard lock(m_lock);
    RETURN_IF_FAILED(CheckShutdown());
    *state = m_state;
    return S_OK;
}

// ---- IKsControl (pin level: nothing supported) ----

IFACEMETHODIMP MediaStream::KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG*)
{
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

IFACEMETHODIMP MediaStream::KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG*)
{
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

IFACEMETHODIMP MediaStream::KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG*)
{
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}
