#include "pch.h"
#include "App.xaml.h"
#include "../common/PanelIpc.h"

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    // One panel at a time. The tray app normally brings an open panel forward itself; this covers starting the exe
    // by hand while one is already open.
    HANDLE instance = CreateMutexW(nullptr, FALSE, panelipc::kInstanceMutex);
    if (instance && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (HWND other = FindWindowW(L"WinUIDesktopWin32WindowClass", panelipc::kPanelTitle))
        {
            if (IsIconic(other))
                ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        return 0;
    }

    winrt::init_apartment(winrt::apartment_type::single_threaded);
    winrt::Microsoft::UI::Xaml::Application::Start([](auto&&) { winrt::make<winrt::EosPanel::implementation::App>(); });
    if (instance)
        CloseHandle(instance);
    return 0;
}
