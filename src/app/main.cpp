// Tray app: turns a USB-connected Canon EOS camera into a Windows webcam.
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <objbase.h>
#include <gdiplus.h>
#include <memory>
#include <string>

#include "CameraService.h"
#include "ControlPanel.h"
#include "../common/Ids.h"
#include "../common/Log.h"

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace
{
    constexpr UINT WM_TRAY = WM_APP + 1;
    constexpr UINT WM_SERVICE = WM_APP + 2;
    constexpr UINT WM_SHOWPANEL = WM_APP + 3;
    constexpr UINT kTrayId = 1;

    enum : UINT { IdOpen = 1, IdAutostart, IdLogs, IdExit };
    enum IconState { IconNoCamera, IconReady, IconStreaming, IconError, IconCount };

    struct App
    {
        HWND hwnd = nullptr;
        CameraService service;
        std::unique_ptr<ControlPanel> panel;
        UINT taskbarCreated = 0;
        HICON icons[IconCount]{};
        HICON bigIcon = nullptr;
        int iconState = -1;
        ipc::CameraState lastState = ipc::CameraState::NoCamera;
        std::wstring tip;
        bool stopped = false;
    };
    App* g_app = nullptr;

    HICON DrawIcon(int size, Gdiplus::Color dot)
    {
        using namespace Gdiplus;
        Bitmap bmp(size, size, PixelFormat32bppARGB);
        Graphics g(&bmp);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.Clear(Color(0, 0, 0, 0));
        const REAL u = size / 32.0f;
        SolidBrush body(Color(255, 46, 50, 58));
        Pen edge(Color(255, 210, 214, 222), 1.6f * u);
        g.FillRectangle(&body, 11 * u, 5 * u, 10 * u, 5 * u);
        g.FillRectangle(&body, 2 * u, 9 * u, 28 * u, 18 * u);
        g.DrawRectangle(&edge, 2 * u, 9 * u, 28 * u, 18 * u);
        SolidBrush lens(Color(255, 20, 22, 26));
        g.FillEllipse(&lens, 9 * u, 11 * u, 14 * u, 14 * u);
        g.DrawEllipse(&edge, 9 * u, 11 * u, 14 * u, 14 * u);
        SolidBrush glass(Color(255, 90, 110, 140));
        g.FillEllipse(&glass, 13 * u, 15 * u, 6 * u, 6 * u);
        SolidBrush status(dot);
        Pen ring(Color(255, 255, 255, 255), 1.4f * u);
        g.FillEllipse(&status, 21 * u, 19 * u, 10 * u, 10 * u);
        g.DrawEllipse(&ring, 21 * u, 19 * u, 10 * u, 10 * u);
        HICON icon = nullptr;
        bmp.GetHICON(&icon);
        return icon;
    }

    std::wstring ExePath()
    {
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        return path;
    }

    bool AutostartEnabled()
    {
        wchar_t value[1024];
        DWORD size = sizeof(value);
        return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kAppName, RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS;
    }

    void SetAutostart(bool enable)
    {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
            return;
        if (enable)
        {
            std::wstring cmd = L"\"" + ExePath() + L"\" --background";
            RegSetValueExW(key, kAppName, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
        }
        else
            RegDeleteValueW(key, kAppName);
        RegCloseKey(key);
    }

    void TrayUpdate(bool add)
    {
        NOTIFYICONDATAW nid{ sizeof(nid) };
        nid.hWnd = g_app->hwnd;
        nid.uID = kTrayId;
        nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
        nid.uCallbackMessage = WM_TRAY;
        nid.hIcon = g_app->icons[g_app->iconState < 0 ? IconNoCamera : g_app->iconState];
        wcsncpy_s(nid.szTip, g_app->tip.empty() ? kAppName : g_app->tip.c_str(), _TRUNCATE);
        if (add)
        {
            Shell_NotifyIconW(NIM_ADD, &nid);
            nid.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &nid);
        }
        else
            Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    void Balloon(const wchar_t* title, const std::wstring& text)
    {
        NOTIFYICONDATAW nid{ sizeof(nid) };
        nid.hWnd = g_app->hwnd;
        nid.uID = kTrayId;
        nid.uFlags = NIF_INFO;
        nid.dwInfoFlags = NIIF_INFO | NIIF_RESPECT_QUIET_TIME;
        wcsncpy_s(nid.szInfoTitle, title, _TRUNCATE);
        wcsncpy_s(nid.szInfo, text.c_str(), _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    void OnServiceChanged()
    {
        ServiceSnapshot s = g_app->service.Snapshot();
        int state = IconNoCamera;
        std::wstring tip = kAppName;
        switch (s.state)
        {
        case ipc::CameraState::Ready: state = IconReady; tip = s.cameraName + L": webcam ready"; break;
        case ipc::CameraState::Streaming:
            state = IconStreaming;
            tip = s.cameraName + (s.clientStreaming ? L": webcam in use" : L": live view");
            break;
        case ipc::CameraState::Error: state = IconError; tip = L"Canon Old EOS Camera Driver: camera error"; break;
        case ipc::CameraState::Connecting: state = IconReady; tip = L"Canon Old EOS Camera Driver: connecting"; break;
        default: tip = L"Canon Old EOS Camera Driver: no camera"; break;
        }
        if (state != g_app->iconState || tip != g_app->tip)
        {
            g_app->iconState = state;
            g_app->tip = tip;
            TrayUpdate(false);
        }
        bool wasConnected = g_app->lastState == ipc::CameraState::Ready || g_app->lastState == ipc::CameraState::Streaming;
        bool connected = s.state == ipc::CameraState::Ready || s.state == ipc::CameraState::Streaming;
        if (connected && !wasConnected && s.virtualCamera)
            Balloon(L"Webcam ready", s.cameraName + L" is now available as a webcam.");
        else if (!connected && wasConnected && s.state == ipc::CameraState::NoCamera)
            Balloon(L"Camera disconnected", L"The webcam was removed. It comes back when you reconnect the camera.");
        g_app->lastState = s.state;
        if (g_app->panel)
            g_app->panel->Refresh();
    }

    void ShowMenu()
    {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, 0, g_app->tip.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IdOpen, L"Open control panel");
        AppendMenuW(menu, MF_STRING | (AutostartEnabled() ? MF_CHECKED : 0), IdAutostart, L"Start with Windows");
        AppendMenuW(menu, MF_STRING, IdLogs, L"Open log folder");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IdExit, L"Exit");
        SetMenuDefaultItem(menu, IdOpen, FALSE);
        POINT pt;
        GetCursorPos(&pt);
        SetForegroundWindow(g_app->hwnd);
        UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, g_app->hwnd, nullptr);
        DestroyMenu(menu);
        switch (cmd)
        {
        case IdOpen: g_app->panel->Show(); break;
        case IdAutostart: SetAutostart(!AutostartEnabled()); break;
        case IdLogs: ShellExecuteW(nullptr, L"open", logging::LogDirectory().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case IdExit: DestroyWindow(g_app->hwnd); break;
        default: break;
        }
    }

    void StopService()
    {
        if (!g_app->stopped)
        {
            g_app->stopped = true;
            g_app->service.Stop();
        }
    }

    LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (g_app && msg == g_app->taskbarCreated && msg != 0)
        {
            TrayUpdate(true);
            return 0;
        }
        switch (msg)
        {
        case WM_TRAY:
            switch (LOWORD(lp))
            {
            case WM_LBUTTONUP:
            case NIN_SELECT:
            case NIN_KEYSELECT:
                g_app->panel->Show();
                break;
            case WM_CONTEXTMENU:
            case WM_RBUTTONUP:
                ShowMenu();
                break;
            }
            return 0;
        case WM_SERVICE:
            OnServiceChanged();
            return 0;
        case WM_SHOWPANEL:
            g_app->panel->Show();
            return 0;
        case WM_ENDSESSION:
            if (wp)
                StopService();
            return 0;
        case WM_DESTROY:
        {
            StopService();
            NOTIFYICONDATAW nid{ sizeof(nid) };
            nid.hWnd = hwnd;
            nid.uID = kTrayId;
            Shell_NotifyIconW(NIM_DELETE, &nid);
            PostQuitMessage(0);
            return 0;
        }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR cmdLine, int)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    logging::Init(L"app");
    std::wstring args = cmdLine ? cmdLine : L"";
    bool background = args.find(L"--background") != std::wstring::npos;

    HANDLE mutex = CreateMutexW(nullptr, TRUE, kAppMutex);
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (HWND other = FindWindowW(kMainWindowClass, nullptr))
        {
            if (!background)
                PostMessageW(other, WM_SHOWPANEL, 0, 0);
        }
        return 0;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);
    Gdiplus::GdiplusStartupInput gsi;
    ULONG_PTR gdiplusToken = 0;
    Gdiplus::GdiplusStartup(&gdiplusToken, &gsi, nullptr);

    App app;
    g_app = &app;
    int smallSize = GetSystemMetrics(SM_CXSMICON);
    app.icons[IconNoCamera] = DrawIcon(smallSize, Gdiplus::Color(255, 140, 140, 140));
    app.icons[IconReady] = DrawIcon(smallSize, Gdiplus::Color(255, 60, 140, 240));
    app.icons[IconStreaming] = DrawIcon(smallSize, Gdiplus::Color(255, 40, 200, 90));
    app.icons[IconError] = DrawIcon(smallSize, Gdiplus::Color(255, 240, 150, 40));
    app.bigIcon = DrawIcon(GetSystemMetrics(SM_CXICON), Gdiplus::Color(255, 40, 200, 90));
    app.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = MainProc;
    wc.hInstance = instance;
    wc.lpszClassName = kMainWindowClass;
    wc.hIcon = app.bigIcon;
    RegisterClassExW(&wc);
    app.hwnd = CreateWindowExW(0, kMainWindowClass, kAppName, WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!app.hwnd)
        return 1;

    app.panel = std::make_unique<ControlPanel>(app.service);
    app.tip = L"Canon Old EOS Camera Driver: no camera";
    app.iconState = IconNoCamera;
    TrayUpdate(true);

    LOG(L"App: start (%ls)", background ? L"background" : L"interactive");
    if (!app.service.Start(app.hwnd, WM_SERVICE))
    {
        MessageBoxW(nullptr, L"Could not start the camera service.", kAppName, MB_ICONERROR);
        return 1;
    }
    if (!background)
    {
        app.panel->Show();
        if (HWND p = app.panel->Window())
        {
            SendMessageW(p, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(app.bigIcon));
            SendMessageW(p, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(app.icons[IconStreaming]));
        }
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        HWND panel = app.panel ? app.panel->Window() : nullptr;
        if (panel && IsDialogMessageW(panel, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    StopService();
    app.panel.reset();
    for (HICON i : app.icons)
        if (i)
            DestroyIcon(i);
    if (app.bigIcon)
        DestroyIcon(app.bigIcon);
    Gdiplus::GdiplusShutdown(gdiplusToken);
    CoUninitialize();
    LOG(L"App: exit");
    if (mutex)
        CloseHandle(mutex);
    return 0;
}
