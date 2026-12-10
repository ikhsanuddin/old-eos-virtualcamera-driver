#pragma once
#include "Common.h"
#include "FrameRenderer.h"
#include <deque>
#include <mutex>

class MediaStream : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
    Microsoft::WRL::ChainInterfaces<IMFMediaStream2, IMFMediaStream, IMFMediaEventGenerator>,
    IKsControl>
{
public:
    MediaStream() = default;
    ~MediaStream() override;

    HRESULT Initialize(IMFMediaSource* source, DWORD id);
    HRESULT Start(IMFMediaType* type);
    HRESULT Stop();
    void Shutdown();
    bool IsActive();
    IMFStreamDescriptor* Descriptor() const { return m_descriptor.Get(); }
    HRESULT GetAttributes(IMFAttributes** attributes);

    // IMFMediaEventGenerator
    IFACEMETHODIMP GetEvent(DWORD flags, IMFMediaEvent** event) override;
    IFACEMETHODIMP BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override;
    IFACEMETHODIMP EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override;
    IFACEMETHODIMP QueueEvent(MediaEventType type, REFGUID extendedType, HRESULT status, const PROPVARIANT* value) override;

    // IMFMediaStream
    IFACEMETHODIMP GetMediaSource(IMFMediaSource** source) override;
    IFACEMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** descriptor) override;
    IFACEMETHODIMP RequestSample(IUnknown* token) override;

    // IMFMediaStream2
    IFACEMETHODIMP SetStreamState(MF_STREAM_STATE state) override;
    IFACEMETHODIMP GetStreamState(MF_STREAM_STATE* state) override;

    // IKsControl
    IFACEMETHODIMP KsProperty(PKSPROPERTY property, ULONG propertyLength, LPVOID data, ULONG dataLength, ULONG* bytesReturned) override;
    IFACEMETHODIMP KsMethod(PKSMETHOD method, ULONG methodLength, LPVOID data, ULONG dataLength, ULONG* bytesReturned) override;
    IFACEMETHODIMP KsEvent(PKSEVENT event, ULONG eventLength, LPVOID data, ULONG dataLength, ULONG* bytesReturned) override;

private:
    static DWORD WINAPI WorkerProc(void* param);
    void Worker();
    HRESULT Deliver(IUnknown* token, LONGLONG time);
    void StopWorker();
    HRESULT CheckShutdown() const { return m_shutdown ? MF_E_SHUTDOWN : S_OK; }

    std::mutex m_lock;
    Microsoft::WRL::ComPtr<IMFMediaEventQueue> m_queue;
    Microsoft::WRL::ComPtr<IMFMediaSource> m_source;
    Microsoft::WRL::ComPtr<IMFStreamDescriptor> m_descriptor;
    Microsoft::WRL::ComPtr<IMFAttributes> m_attributes;
    Microsoft::WRL::ComPtr<IMFVideoSampleAllocatorEx> m_allocator;
    bool m_allocatorReady = false;
    MF_STREAM_STATE m_state = MF_STREAM_STATE_STOPPED;
    bool m_shutdown = false;
    bool m_counted = false;
    DWORD m_id = 0;
    std::deque<Microsoft::WRL::ComPtr<IUnknown>> m_tokens;

    HANDLE m_thread = nullptr;
    HANDLE m_stopEvent = nullptr;
    GUID m_subtype = MFVideoFormat_NV12;
    UINT32 m_width = 0, m_height = 0;
    LONGLONG m_period = 10'000'000 / kFps;
    FrameRenderer m_renderer; // used by the worker thread only while it runs
    ULONG m_delivered = 0;
};
