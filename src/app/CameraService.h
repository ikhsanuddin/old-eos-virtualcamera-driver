// Owns the camera connection, the virtual camera lifecycle and the frame pipeline.
// Runs on its own MTA thread; the UI talks to it through Post()/SetControl()/Snapshot().
#pragma once
#include "../common/Ipc.h"
#include "../ptp/EosCamera.h"
#include "FramePipeline.h"
#include "SharedProducer.h"
#include "VirtualCamera.h"

#include <cfgmgr32.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ServiceSnapshot
{
    ipc::CameraState state = ipc::CameraState::NoCamera;
    std::wstring cameraName;
    std::wstring status;
    bool virtualCamera = false;
    bool liveView = false;
    bool clientStreaming = false;
    double fps = 0;
    uint32_t outputWidth = 0, outputHeight = 0;
    std::vector<eos::Property> properties;
    ipc::ControlState controls[ipc::kControlCount]{};
    uint64_t serial = 0;
};

class CameraService
{
public:
    using Task = std::function<void(eos::EosCamera&)>;

    bool Start(HWND notifyWindow, UINT notifyMessage);
    void Stop();

    void Post(Task task);                                    // runs on the camera thread when connected
    void SetControl(ipc::Control c, LONG value, LONG flags); // same path as Windows camera controls
    void FocusStep(int amount);                              // -3..3, lens drive
    void AutoFocus();
    void TakePhoto();
    void SetPreview(bool wanted);
    ServiceSnapshot Snapshot();
    bool Preview(std::vector<uint8_t>& bgra, uint32_t& width, uint32_t& height, uint64_t& seq);

private:
    void Run();
    void FrameWorker();
    static DWORD CALLBACK OnDeviceNotify(HCMNOTIFICATION, PVOID context, CM_NOTIFY_ACTION action, PCM_NOTIFY_EVENT_DATA data, DWORD size);

    void TryConnect();
    void HandleDisconnect(const std::wstring& reason);
    void StartLive();
    void StopLive();
    void FetchFrame();
    void PollCamera();
    void ProcessCommands();
    void RunTasks();
    void ApplyCommand(ipc::CommandType type, ipc::Control control, LONG value, LONG flags);
    void ApplyControl(ipc::Control control, LONG value, LONG flags);
    void DriveFocus(int delta);
    // Shoots to the PC, saves every file under Pictures\\<camera name> and returns the JPEG (if any).
    HRESULT CapturePhoto(std::vector<uint8_t>* jpeg);
    // Photo request from the virtual camera's photo stream (Windows Camera's shutter button).
    void HandlePhotoRequest(LONG id);
    void PublishControls();
    void PublishState(ipc::CameraState state, const std::wstring& status);
    void UpdateSnapshot();
    void Notify();
    bool TransportFailure(HRESULT hr);
    void LoadSettings();
    void SaveSettings();

    HWND m_notifyWindow = nullptr;
    UINT m_notifyMessage = 0;
    std::thread m_thread;
    std::thread m_frameThread;
    HANDLE m_quit = nullptr;
    HANDLE m_wake = nullptr;
    HANDLE m_deviceEvent = nullptr;
    HCMNOTIFICATION m_notification = nullptr;
    std::atomic<bool> m_deviceChanged{ true };
    std::atomic<bool> m_removed{ false };
    std::mutex m_deviceLock;
    std::wstring m_deviceId;

    // Camera thread state
    eos::EosCamera m_camera;
    VirtualCamera m_vcam;
    SharedProducer m_shared;
    ipc::CameraState m_state = ipc::CameraState::NoCamera;
    std::wstring m_status;
    std::wstring m_lastPhoto;
    ULONGLONG m_vcamRetry = 0;
    bool m_liveView = false;
    ULONGLONG m_liveStarted = 0;
    ULONGLONG m_lastFrame = 0;
    int m_failures = 0;
    DWORD m_nextWait = 100;
    int m_focusPos = 50;
    bool m_focusAuto = false;
    ipc::ControlState m_controls[ipc::kControlCount]{};

    // Shared with the UI thread
    std::mutex m_taskLock;
    std::deque<Task> m_tasks;
    std::atomic<bool> m_previewWanted{ false };
    std::mutex m_snapshotLock;
    ServiceSnapshot m_snapshot;

    // Frame worker mailbox
    std::mutex m_frameLock;
    std::condition_variable m_frameCv;
    std::vector<uint8_t> m_jpeg;
    std::vector<uint8_t> m_lastLiveJpeg; // newest live view frame, the fallback photo
    LONG m_flashMode = 0;               // 0 off, 1 on, 2 auto
    bool m_hasJpeg = false;
    bool m_frameQuit = false;
    PipelineSettings m_settings;
    std::mutex m_previewLock;
    std::vector<uint8_t> m_previewBgra;
    uint32_t m_previewW = 0, m_previewH = 0;
    uint64_t m_previewSeq = 0;
    std::atomic<uint32_t> m_published{ 0 };
    std::atomic<uint32_t> m_outW{ 0 }, m_outH{ 0 };
    ULONGLONG m_fpsTick = 0;
    uint32_t m_fpsBase = 0;
    double m_fps = 0;
};
