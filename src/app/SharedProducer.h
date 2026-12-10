// App side of the shared-memory channel: publishes frames, state and control ranges, consumes commands.
#pragma once
#include "../common/Ipc.h"
#include <string>
#include <vector>

class SharedProducer
{
public:
    ~SharedProducer();

    bool TryOpen();                 // opens (or, when privileged, creates) the section
    bool IsOpen() const { return m_shared != nullptr; }
    HANDLE CommandEvent() const { return m_commandEvent; }

    void Heartbeat();
    void SetState(ipc::CameraState state, const std::wstring& name, const std::wstring& status);
    bool Demand(ULONGLONG staleMs = 3000) const;  // a client is streaming
    void RequestedSize(uint32_t& width, uint32_t& height) const;
    void Publish(const uint8_t* nv12, uint32_t width, uint32_t height);
    bool NextCommand(ipc::Command& command);
    void SetControl(ipc::Control c, const ipc::ControlState& state);
    // Answers photo request id with a JPEG (result S_OK = real photo, S_FALSE = live view frame instead).
    void PublishPhoto(LONG id, const std::vector<uint8_t>& jpeg, HRESULT result);
    void Detach();                  // marks the app as gone (clean exit)

private:
    HANDLE m_section = nullptr;
    HANDLE m_commandEvent = nullptr;
    ipc::Shared* m_shared = nullptr;
    LONG m_commandRead = 0;
    ULONGLONG m_lastAttempt = 0;
};
