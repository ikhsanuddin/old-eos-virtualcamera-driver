#pragma once
#include "MainWindow.g.h"
#include "TrayLink.h"
#include "WrapPanel.h" // XamlTypeInfo.g.cpp needs every XAML type's implementation

namespace winrt::EosPanel::implementation
{
    struct MainWindow : MainWindowT<MainWindow>
    {
        MainWindow();

        void OnRootSizeChanged(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::SizeChangedEventArgs const&);
        void OnPreviewTapped(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::Input::TappedRoutedEventArgs const&);
        void OnTakePhoto(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnAutofocus(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnFocusStep(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnMagnify(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnFlash(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);

    private:
        // A camera property: a combo box when it can be changed from here, otherwise a label and its value.
        struct PropertyRow
        {
            uint32_t code = 0;
            Microsoft::UI::Xaml::Controls::ComboBox combo{ nullptr };
            Microsoft::UI::Xaml::Controls::TextBlock value{ nullptr };
            std::vector<uint32_t> values; // what the combo's items stand for
            ULONGLONG holdUntil = 0;      // after a change, wait for the camera before showing its value again
        };
        struct SliderRow
        {
            ipc::Control control{};
            Microsoft::UI::Xaml::Controls::Slider slider{ nullptr };
            Microsoft::UI::Xaml::Controls::TextBlock value{ nullptr };
            ULONGLONG holdUntil = 0;
        };
        struct Card
        {
            Microsoft::UI::Xaml::Controls::Border element{ nullptr };
            double weight = 1; // rough height, to balance the columns
        };

        void SetupWindow();
        void BuildCards();
        Microsoft::UI::Xaml::Controls::StackPanel AddCard(const wchar_t* glyph, const wchar_t* title, double weight);
        void AddChoice(Microsoft::UI::Xaml::Controls::StackPanel const& body, uint32_t code, const wchar_t* label);
        void AddInfo(Microsoft::UI::Xaml::Controls::StackPanel const& body, uint32_t code, const wchar_t* label);
        void AddSlider(Microsoft::UI::Xaml::Controls::StackPanel const& body, ipc::Control control, const wchar_t* label);
        template <typename T> T Resource(const wchar_t* key);

        void Tick();
        void ShowSnapshot(const panelipc::Snapshot& s);
        void ShowNoApp();
        void ShowFrame(uint32_t width, uint32_t height);
        void ClearPreview(const wchar_t* text);
        void SetCameraCommands(bool enabled);
        void SelectMagnify(int magnification);
        void Send(panelipc::Command command, int64_t a = 0, int64_t b = 0, int64_t c = 0);
        void StartTrayApp();

        void UpdateLayoutMode();
        void PlaceHero(bool inScroll);
        void LayoutCards(int columns);

        HWND m_hwnd = nullptr;
        TrayLink m_link;
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_timer{ nullptr };
        ULONGLONG m_nextOpen = 0, m_nextCheck = 0;
        uint64_t m_snapshotSeq = 0, m_previewSeq = 0;
        ipc::CameraState m_state = ipc::CameraState::NoApp;
        bool m_noAppShown = false;
        bool m_updating = false;

        std::vector<PropertyRow> m_properties;
        std::vector<SliderRow> m_sliders;
        std::vector<Card> m_cards;
        Microsoft::UI::Xaml::Controls::Button m_resetButton{ nullptr };
        std::vector<Microsoft::UI::Xaml::Controls::StackPanel> m_columns;
        bool m_heroInScroll = false;

        std::vector<uint8_t> m_frame;
        Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_bitmap{ nullptr };
        uint32_t m_bitmapWidth = 0, m_bitmapHeight = 0;
        double m_aspect = 16.0 / 9.0;
    };
}

namespace winrt::EosPanel::factory_implementation
{
    struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow> {};
}
