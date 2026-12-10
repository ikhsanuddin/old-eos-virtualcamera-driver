// Independent photo stream (PINNAME_IMAGE). Each sample the pipeline requests is one photo: the stream asks the
// app for a real shutter release and delivers the camera's full-size JPEG as one MJPG sample.
// (Frame Server never sends KS_VideoControlFlag_Trigger to a virtual camera, so the trigger can't be used.)
#pragma once
#include "Common.h"
#include <deque>
#include <vector>
#include <mutex>

class PhotoStream : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
    Microsoft::WRL::ChainInterfaces<IMFMediaStream2, IMFMediaStream, IMFMediaEventGenerator>,
    IKsControl>
{
public:
    PhotoStream() = default;
    ~PhotoStream() override;

    HRESULT Initialize(IMFMediaSource* source, DWORD id);
    HRESULT Start(IMFMediaType* type);
    HRESULT Stop();
    void Shutdown();
    bool IsActive();
    IMFStreamDescriptor* Descriptor() const { return m_descriptor.Get(); }
    HRESULT GetAttributes(IMFAttributes** attributes);
    // Queues one photo; it is delivered when the app returns it and a sample was requested.
    HRESULT Trigger();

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

    // IKsControl (pin level: only VIDEOCONTROL caps and mode)
    IFACEMETHODIMP KsProperty(PKSPROPERTY property, ULONG propertyLength, LPVOID data, ULONG dataLength, ULONG* bytesReturned) override;
    IFACEMETHODIMP KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG*) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    IFACEMETHODIMP KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG*) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }

private:
    static DWORD WINAPI WorkerProc(void* param);
    void Worker();
    HRESULT Deliver(const std::vector<uint8_t>& jpeg);
    void StopWorker();
    HRESULT CheckShutdown() const { return m_shutdown ? MF_E_SHUTDOWN : S_OK; }

    std::mutex m_lock;
    Microsoft::WRL::ComPtr<IMFMediaEventQueue> m_queue;
    Microsoft::WRL::ComPtr<IMFMediaSource> m_source;
    Microsoft::WRL::ComPtr<IMFStreamDescriptor> m_descriptor;
    Microsoft::WRL::ComPtr<IMFAttributes> m_attributes;
    MF_STREAM_STATE m_state = MF_STREAM_STATE_STOPPED;
    bool m_shutdown = false;
    DWORD m_id = 0;
    std::deque<Microsoft::WRL::ComPtr<IUnknown>> m_tokens;
    LONG m_pendingTriggers = 0;

    HANDLE m_thread = nullptr;
    HANDLE m_stopEvent = nullptr;
    HANDLE m_wakeEvent = nullptr; // trigger or new token
};
