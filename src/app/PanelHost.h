// The tray app's side of the control panel. The panel itself (CanonOldEosCameraPanel.exe, WinUI 3) runs in its own
// process so the tray app stays small; this class launches it, publishes the camera snapshot and the live preview
// into the shared section, and carries out the commands the panel sends. Live view runs while a panel is connected.
#pragma once
#include <windows.h>
#include <cstdint>
#include <vector>
#include "CameraService.h"
#include "../common/PanelIpc.h"

class PanelHost
{
public:
    static constexpr UINT_PTR kPreviewTimer = 2;

    explicit PanelHost(CameraService& service) : m_service(service) {}
    ~PanelHost();

    // window gets WM_COPYDATA from the panel, kPreviewTimer ticks, and exitMessage when the panel process ends.
    bool Init(HWND window, UINT exitMessage);
    void Open();  // show the panel, starting it if needed
    void Close(); // ask a connected panel to close (the tray app is exiting)
    void Publish();      // the service snapshot changed
    void PumpPreview();  // kPreviewTimer
    bool OnCopyData(const COPYDATASTRUCT* data);
    void OnPanelExited();

private:
    void Handle(const panelipc::CommandData& c);
    void Connect(HWND panel);
    void Disconnect();
    panelipc::Header* Head() const { return reinterpret_cast<panelipc::Header*>(m_view); }
    bool Lock();
    void Unlock();

    CameraService& m_service;
    HWND m_window = nullptr;
    UINT m_exitMessage = 0;
    HANDLE m_section = nullptr;
    HANDLE m_lock = nullptr;
    uint8_t* m_view = nullptr;
    HWND m_panel = nullptr;
    HANDLE m_process = nullptr;
    HANDLE m_wait = nullptr;
    std::vector<uint8_t> m_preview;
    uint32_t m_previewW = 0, m_previewH = 0;
    uint64_t m_previewSeq = 0;
};
