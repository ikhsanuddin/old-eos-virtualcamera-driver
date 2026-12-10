// Media-source side of the shared-memory channel to the tray app.
#pragma once
#include "Common.h"
#include <vector>

class SharedChannel
{
public:
    static SharedChannel& Instance();

    // Maps the section (creating it if needed). Cheap after the first success.
    ipc::Shared* Get();

    bool AppAlive();
    ipc::CameraState State();
    // Copies the newest camera frame if it is newer than lastSeq and fresh. Returns false otherwise.
    bool CopyFrame(LONG64& seq, std::vector<uint8_t>& nv12, uint32_t& width, uint32_t& height);
    void StreamStarted(uint32_t width, uint32_t height, uint32_t fps);
    void StreamStopped();
    void Heartbeat();
    void PushCommand(ipc::CommandType type, ipc::Control control, LONG value, LONG flags);
    ipc::ControlState GetControl(ipc::Control c);
    void UpdateControl(ipc::Control c, LONG value, LONG flags);
    // Asks the app for a still photo; returns the request id (0 if the app is not running).
    LONG RequestPhoto();
    // Copies the photo for request id once the app has delivered it.
    bool FetchPhoto(LONG id, std::vector<uint8_t>& jpeg, HRESULT& result);

private:
    SharedChannel() = default;
    bool Open();

    SRWLOCK m_lock = SRWLOCK_INIT;
    HANDLE m_section = nullptr;
    HANDLE m_commandEvent = nullptr;
    ipc::Shared* m_shared = nullptr;
    ULONGLONG m_lastAttempt = 0;
};
