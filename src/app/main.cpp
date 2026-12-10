// Tray app: turns a USB-connected Canon EOS camera into a Windows webcam.
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <objbase.h>
#include <gdiplus.h>
#include <shlwapi.h>
#include <memory>
#include <string>

#include "CameraService.h"
#include "PanelHost.h"
#include "../common/Ids.h"
#include "../common/Log.h"

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace
{
    constexpr UINT WM_TRAY = WM_APP + 1;
    constexpr UINT WM_SERVICE = WM_APP + 2;
    constexpr UINT WM_SHOWPANEL = WM_APP + 3;
    constexpr UINT WM_PANELEXIT = WM_APP + 4;
    constexpr UINT kTrayId = 1;

    enum : UINT { IdOpen = 1, IdAutostart, IdLogs, IdExit };
    enum IconState { IconNoCamera, IconReady, IconStreaming, IconError, IconCount };

    struct App
    {
        HWND hwnd = nullptr;
        CameraService service;
        std::unique_ptr<PanelHost> panel;
        UINT taskbarCreated = 0;
        HICON icons[IconCount]{};
        int iconState = -1;
        ipc::CameraState lastState = ipc::CameraState::NoCamera;
        std::wstring tip;
        bool stopped = false;
    };
    App* g_app = nullptr;

    // The app icon frame closest to size, straight from the .ico resource (its frames are PNG).
    std::unique_ptr<Gdiplus::Bitmap> LoadAppIcon(HINSTANCE instance, int size)
    {
        HRSRC dirRes = FindResourceW(instance, MAKEINTRESOURCEW(1), RT_GROUP_ICON);
        void* dir = dirRes ? LockResource(LoadResource(instance, dirRes)) : nullptr;
        int id = dir ? LookupIconIdFromDirectoryEx(static_cast<PBYTE>(dir), TRUE, size, size, LR_DEFAULTCOLOR) : 0;
        HRSRC iconRes = id ? FindResourceW(instance, MAKEINTRESOURCEW(id), RT_ICON) : nullptr;
        const BYTE* data = iconRes ? static_cast<const BYTE*>(LockResource(LoadResource(instance, iconRes))) : nullptr;
        if (!data)
            return nullptr;
        IStream* stream = SHCreateMemStream(data, SizeofResource(instance, iconRes));
        if (!stream)
            return nullptr;
        auto bmp = std::make_unique<Gdiplus::Bitmap>(stream);
        stream->Release();
        return bmp->GetLastStatus() == Gdiplus::Ok ? std::move(bmp) : nullptr;
    }

    // Tray icon: the app icon, greyed out when there's no camera, with a status dot in the corner.
    HICON DrawIcon(HINSTANCE instance, int size, bool grey, Gdiplus::Color dot)
    {
        using namespace Gdiplus;
        Bitmap bmp(size, size, PixelFormat32bppARGB);
        Graphics g(&bmp);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        g.Clear(Color(0, 0, 0, 0));
        if (auto src = LoadAppIcon(instance, size))
        {
            ImageAttributes attrs;
            ColorMatrix greyMatrix = { {
                { 0.30f, 0.30f, 0.30f, 0, 0 },
                { 0.59f, 0.59f, 0.59f, 0, 0 },
                { 0.11f, 0.11f, 0.11f, 0, 0 },
                { 0, 0, 0, 0.75f, 0 },
                { 0, 0, 0, 0, 1 },
            } };
            if (grey)
                attrs.SetColorMatrix(&greyMatrix);
            g.DrawImage(src.get(), Rect(0, 0, size, size), 0, 0, static_cast<INT>(src->GetWidth()),
                static_cast<INT>(src->GetHeight()), UnitPixel, grey ? &attrs : nullptr);
        }
        if (dot.GetA())
        {
            const REAL d = size * 0.46f;
            const REAL x = size - d - 0.5f, y = size - d - 0.5f;
            SolidBrush fill(dot);
            Pen ring(Color(255, 255, 255, 255), size / 16.0f * 1.3f);
            g.FillEllipse(&fill, x, y, d, d);
            g.DrawEllipse(&ring, x, y, d, d);
        }
        HICON icon = nullptr;
        bmp.GetHICON(&icon);
        return icon;
    }

    // Win32 popup menus are light-only unless the process opts in. uxtheme exports the switch by ordinal only
    // (135 SetPreferredAppMode, 136 FlushMenuThemes, both since Windows 10 1903); with "allow dark" the tray menu
    // follows the system's app mode. If the ordinals are ever gone, the menu just stays light.
    void AllowDarkMenus()
    {
        HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!ux)
            return;
        using SetPreferredAppModeFn = int(WINAPI*)(int);
        using FlushMenuThemesFn = void(WINAPI*)();
        auto setMode = reinterpret_cast<SetPreferredAppModeFn>(GetProcAddress(ux, MAKEINTRESOURCEA(135)));
        auto flush = reinterpret_cast<FlushMenuThemesFn>(GetProcAddress(ux, MAKEINTRESOURCEA(136)));
        if (setMode)
            setMode(1); // AllowDark
        if (flush)
            flush();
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
            g_app->panel->Publish();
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
        case IdOpen: g_app->panel->Open(); break;
        case IdAutostart: SetAutostart(!AutostartEnabled()); break;
        case IdLogs: ShellExecuteW(nullptr, L"open", logging::LogDirectory().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case IdExit:
            g_app->panel->Close();
            DestroyWindow(g_app->hwnd);
            break;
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
                g_app->panel->Open();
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
            g_app->panel->Open();
            return 0;
        case WM_PANELEXIT:
            g_app->panel->OnPanelExited();
            return 0;
        case WM_COPYDATA:
            return g_app->panel->OnCopyData(reinterpret_cast<const COPYDATASTRUCT*>(lp)) ? TRUE : FALSE;
        case WM_TIMER:
            if (wp == PanelHost::kPreviewTimer)
                g_app->panel->PumpPreview();
            return 0;
        case WM_SETTINGCHANGE:
            if (lp && lstrcmpiW(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0)
                AllowDarkMenus();
            break;
        case WM_ENDSESSION:
            if (wp)
            {
                g_app->panel->Close();
                StopService();
            }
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
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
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
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    AllowDarkMenus();
    Gdiplus::GdiplusStartupInput gsi;
    ULONG_PTR gdiplusToken = 0;
    Gdiplus::GdiplusStartup(&gdiplusToken, &gsi, nullptr);

    App app;
    g_app = &app;
    int smallSize = GetSystemMetrics(SM_CXSMICON);
    app.icons[IconNoCamera] = DrawIcon(instance, smallSize, true, Gdiplus::Color(0, 0, 0, 0));
    app.icons[IconReady] = DrawIcon(instance, smallSize, false, Gdiplus::Color(0, 0, 0, 0));
    app.icons[IconStreaming] = DrawIcon(instance, smallSize, false, Gdiplus::Color(255, 40, 190, 90));
    app.icons[IconError] = DrawIcon(instance, smallSize, false, Gdiplus::Color(255, 240, 140, 30));
    app.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = MainProc;
    wc.hInstance = instance;
    wc.lpszClassName = kMainWindowClass;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);
    app.hwnd = CreateWindowExW(0, kMainWindowClass, kAppName, WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!app.hwnd)
        return 1;

    app.panel = std::make_unique<PanelHost>(app.service);
    app.panel->Init(app.hwnd, WM_PANELEXIT);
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
        app.panel->Open();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    StopService();
    app.panel.reset();
    for (HICON i : app.icons)
        if (i)
            DestroyIcon(i);
    Gdiplus::GdiplusShutdown(gdiplusToken);
    CoUninitialize();
    LOG(L"App: exit");
    if (mutex)
        CloseHandle(mutex);
    return 0;
}
