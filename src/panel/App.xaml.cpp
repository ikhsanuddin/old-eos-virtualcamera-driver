#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"

namespace winrt::EosPanel::implementation
{
    App::App()
    {
        // The panel follows the Windows app mode. "--theme light" or "--theme dark" overrides it, which is handy for
        // checking both looks without changing the system setting.
        std::wstring args = GetCommandLineW();
        if (args.find(L"--theme light") != std::wstring::npos)
            RequestedTheme(Microsoft::UI::Xaml::ApplicationTheme::Light);
        else if (args.find(L"--theme dark") != std::wstring::npos)
            RequestedTheme(Microsoft::UI::Xaml::ApplicationTheme::Dark);
    }

    void App::OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&)
    {
        m_window = make<MainWindow>();
        m_window.Activate();
    }
}
