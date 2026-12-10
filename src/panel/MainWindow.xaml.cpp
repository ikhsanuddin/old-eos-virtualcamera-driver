#include "pch.h"
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif
#include "../ptp/EosConstants.h"

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media::Imaging;
using Windows::Foundation::IInspectable;
using panelipc::Command;

namespace
{
    // Layout numbers, in effective pixels.
    constexpr double kWideMinWidth = 900;   // below this the window stacks
    constexpr double kNarrowWidth = 640;    // below this margins get tighter
    constexpr double kCardMinWidth = 300;
    constexpr double kCardMaxWidth = 520;
    constexpr double kCardSpacing = 12;
    constexpr double kPaneMinWidth = 300;

    std::wstring FormatControl(ipc::Control control, double value)
    {
        wchar_t buf[32];
        long v = std::lround(value);
        switch (control)
        {
        case ipc::Control::Zoom: swprintf_s(buf, L"%.1fx", value / 100.0); break;
        case ipc::Control::Contrast:
        case ipc::Control::Saturation: swprintf_s(buf, L"%ld%%", v); break;
        default: swprintf_s(buf, v > 0 ? L"+%ld" : L"%ld", v); break;
        }
        return buf;
    }

    double MeasureHeight(UIElement const& element, double width)
    {
        element.Measure({ static_cast<float>(std::max(width, 1.0)), INFINITY });
        return element.DesiredSize().Height;
    }

    int TagNumber(IInspectable const& sender)
    {
        auto tag = sender.as<FrameworkElement>().Tag();
        return tag ? _wtoi(unbox_value<hstring>(tag).c_str()) : 0;
    }
}

namespace winrt::EosPanel::implementation
{
    MainWindow::MainWindow()
    {
        InitializeComponent();
        ExtendsContentIntoTitleBar(true);
        SetTitleBar(AppTitleBar());
        SetupWindow();
        BuildCards();
        ClearPreview(L"Looking for the camera app…");

        m_timer = DispatcherQueue().CreateTimer();
        m_timer.Interval(std::chrono::milliseconds(33));
        m_timer.Tick([this](auto&&, auto&&) { Tick(); });
        m_timer.Start();

        Closed([this](auto&&, auto&&) {
            m_timer.Stop();
            if (m_link.IsOpen())
                m_link.Send(m_hwnd, Command::Bye);
            m_link.Close();
        });
    }

    template <typename T> T MainWindow::Resource(const wchar_t* key)
    {
        return Root().Resources().Lookup(box_value(key)).as<T>();
    }

    void MainWindow::SetupWindow()
    {
        auto window = AppWindow();
        m_hwnd = Microsoft::UI::GetWindowFromWindowId(window.Id());
        // Caption buttons in the same theme as the content (App.xaml.cpp can force one with --theme).
        using Microsoft::UI::Windowing::TitleBarTheme;
        std::wstring args = GetCommandLineW();
        window.TitleBar().PreferredTheme(args.find(L"--theme light") != std::wstring::npos ? TitleBarTheme::Light
            : args.find(L"--theme dark") != std::wstring::npos ? TitleBarTheme::Dark
            : TitleBarTheme::UseDefaultAppMode);

        // Taskbar and Alt+Tab icon from the exe's own icon resource, at the sizes the current DPI wants.
        UINT dpi = GetDpiForWindow(m_hwnd);
        HINSTANCE module = GetModuleHandleW(nullptr);
        int bigSize = GetSystemMetricsForDpi(SM_CXICON, dpi), smallSize = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
        if (auto icon = static_cast<HICON>(LoadImageW(module, MAKEINTRESOURCEW(1), IMAGE_ICON, bigSize, bigSize, LR_SHARED)))
            window.SetIcon(Microsoft::UI::GetIconIdFromIcon(icon));
        if (auto icon = static_cast<HICON>(LoadImageW(module, MAKEINTRESOURCEW(1), IMAGE_ICON, smallSize, smallSize, LR_SHARED)))
            SendMessageW(m_hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));

        BitmapImage logo;
        logo.DecodePixelType(DecodePixelType::Logical);
        logo.DecodePixelWidth(16);
        logo.UriSource(Windows::Foundation::Uri(L"ms-appx:///Assets/AppIcon.png"));
        ImageIconSource iconSource;
        iconSource.ImageSource(logo);
        AppTitleBar().IconSource(iconSource);

        // Start at a comfortable size, centred on the screen, never bigger than the work area.
        double scale = dpi / 96.0;
        auto area = Microsoft::UI::Windowing::DisplayArea::GetFromWindowId(window.Id(),
            Microsoft::UI::Windowing::DisplayAreaFallback::Nearest).WorkArea();
        int w = std::min(static_cast<int>(1360 * scale), area.Width * 92 / 100);
        int h = std::min(static_cast<int>(880 * scale), area.Height * 92 / 100);
        window.MoveAndResize({ area.X + (area.Width - w) / 2, area.Y + (area.Height - h) / 2, w, h });
        if (auto presenter = window.Presenter().try_as<Microsoft::UI::Windowing::OverlappedPresenter>())
        {
            presenter.PreferredMinimumWidth(Windows::Foundation::IReference<int32_t>(static_cast<int32_t>(360 * scale)));
            presenter.PreferredMinimumHeight(Windows::Foundation::IReference<int32_t>(static_cast<int32_t>(480 * scale)));
        }
    }

    // ---------------- settings cards ----------------

    void MainWindow::BuildCards()
    {
        using namespace eos::prop;

        StackPanel body = AddCard(L"", L"Exposure", 7.0);
        AddInfo(body, AutoExposureMode, L"Mode dial");
        AddChoice(body, Aperture, L"Aperture");
        AddChoice(body, ShutterSpeed, L"Shutter speed");
        AddChoice(body, ISOSpeed, L"ISO");
        AddChoice(body, ExpCompensation, L"Exposure compensation");
        AddChoice(body, MeteringMode, L"Metering mode");
        AddChoice(body, AEB, L"Exposure bracketing (AEB)");

        body = AddCard(L"", L"Webcam picture", 7.3);
        TextBlock note;
        note.Style(Resource<Style>(L"NoteTextStyle"));
        note.Text(L"These change the webcam picture only. Photos come straight from the camera.");
        body.Children().Append(note);
        AddSlider(body, ipc::Control::Zoom, L"Zoom");
        AddSlider(body, ipc::Control::Pan, L"Pan");
        AddSlider(body, ipc::Control::Tilt, L"Tilt");
        AddSlider(body, ipc::Control::Brightness, L"Brightness");
        AddSlider(body, ipc::Control::Contrast, L"Contrast");
        AddSlider(body, ipc::Control::Saturation, L"Saturation");
        m_resetButton = Button();
        StackPanel resetContent;
        resetContent.Orientation(Orientation::Horizontal);
        resetContent.Spacing(8);
        FontIcon resetIcon;
        resetIcon.Glyph(L"");
        resetIcon.FontSize(16);
        TextBlock resetText;
        resetText.Text(L"Reset picture");
        resetContent.Children().Append(resetIcon);
        resetContent.Children().Append(resetText);
        m_resetButton.Content(resetContent);
        Automation::AutomationProperties::SetName(m_resetButton, L"Reset picture");
        m_resetButton.Click([this](auto&&, auto&&) { Send(Command::ResetImage); });
        body.Children().Append(m_resetButton);

        body = AddCard(L"", L"Color", 6.5);
        AddChoice(body, WhiteBalance, L"White balance");
        AddChoice(body, WhiteBalanceAdjustA, L"WB shift blue/amber");
        AddChoice(body, WhiteBalanceAdjustB, L"WB shift green/magenta");
        AddChoice(body, PictureStyle, L"Picture style");
        AddChoice(body, AloMode, L"Auto Lighting Optimizer");
        AddChoice(body, ColorSpace, L"Color space");

        body = AddCard(L"", L"Focus and drive", 4.0);
        AddInfo(body, FocusMode, L"Focus mode");
        AddChoice(body, LvAfSystem, L"Live view AF method");
        AddChoice(body, DriveMode, L"Drive mode");
        AddChoice(body, QuickReviewTime, L"Image review time");

        body = AddCard(L"", L"Camera", 2.8);
        AddInfo(body, LensName, L"Lens");
        AddInfo(body, BatteryPower, L"Battery");
        AddInfo(body, AvailableShots, L"Shots left");
        AddInfo(body, ShutterCounter, L"Shutter count");
        AddInfo(body, CaptureDestination, L"Photos saved to");

        SetCameraCommands(false);
    }

    StackPanel MainWindow::AddCard(const wchar_t* glyph, const wchar_t* title, double weight)
    {
        Border card;
        card.Style(Resource<Style>(L"CardStyle"));
        StackPanel body;
        body.Spacing(12);

        StackPanel header;
        header.Orientation(Orientation::Horizontal);
        header.Spacing(10);
        FontIcon icon;
        icon.Glyph(glyph);
        icon.FontSize(16);
        TextBlock text;
        text.Text(title);
        text.Style(Resource<Style>(L"CardTitleStyle"));
        header.Children().Append(icon);
        header.Children().Append(text);
        body.Children().Append(header);

        card.Child(body);
        Automation::AutomationProperties::SetName(card, title);
        m_cards.push_back({ card, weight });
        return body;
    }

    void MainWindow::AddChoice(StackPanel const& body, uint32_t code, const wchar_t* label)
    {
        ComboBox combo;
        combo.Header(box_value(label));
        combo.HorizontalAlignment(HorizontalAlignment::Stretch);
        combo.PlaceholderText(L"Not available");
        combo.IsEnabled(false);
        size_t index = m_properties.size();
        combo.SelectionChanged([this, index](auto&&, auto&&) {
            if (m_updating)
                return;
            PropertyRow& row = m_properties[index];
            int selected = row.combo.SelectedIndex();
            if (selected < 0 || selected >= static_cast<int>(row.values.size()))
                return;
            row.holdUntil = GetTickCount64() + 2500;
            Send(Command::SetProperty, row.code, row.values[selected]);
        });
        body.Children().Append(combo);
        PropertyRow row;
        row.code = code;
        row.combo = combo;
        m_properties.push_back(std::move(row));
    }

    void MainWindow::AddInfo(StackPanel const& body, uint32_t code, const wchar_t* label)
    {
        Grid line;
        line.ColumnSpacing(16);
        ColumnDefinition labelColumn, valueColumn;
        labelColumn.Width(GridLengthHelper::Auto());
        valueColumn.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
        line.ColumnDefinitions().Append(labelColumn);
        line.ColumnDefinitions().Append(valueColumn);
        TextBlock name;
        name.Text(label);
        name.Style(Resource<Style>(L"LabelTextStyle"));
        TextBlock value;
        value.Text(L"-");
        value.Style(Resource<Style>(L"ValueTextStyle"));
        Grid::SetColumn(value, 1);
        line.Children().Append(name);
        line.Children().Append(value);
        body.Children().Append(line);
        PropertyRow row;
        row.code = code;
        row.value = value;
        m_properties.push_back(std::move(row));
    }

    void MainWindow::AddSlider(StackPanel const& body, ipc::Control control, const wchar_t* label)
    {
        ipc::ControlState def = ipc::DefaultControl(control);
        StackPanel item;
        Grid header;
        TextBlock name;
        name.Text(label);
        TextBlock value;
        value.Style(Resource<Style>(L"LabelTextStyle"));
        value.HorizontalAlignment(HorizontalAlignment::Right);
        value.Text(FormatControl(control, def.value));
        header.Children().Append(name);
        header.Children().Append(value);

        Slider slider;
        slider.Minimum(def.min);
        slider.Maximum(def.max);
        slider.StepFrequency(std::max<LONG>(def.step, 1));
        slider.SmallChange(std::max<LONG>(def.step, 1));
        slider.Value(def.value);
        slider.IsThumbToolTipEnabled(false);
        Automation::AutomationProperties::SetName(slider, label);
        size_t index = m_sliders.size();
        slider.ValueChanged([this, index](auto&&, Primitives::RangeBaseValueChangedEventArgs const& e) {
            SliderRow& row = m_sliders[index];
            row.value.Text(FormatControl(row.control, e.NewValue()));
            if (m_updating)
                return;
            row.holdUntil = GetTickCount64() + 1200;
            Send(Command::SetControl, static_cast<int64_t>(row.control), std::lround(e.NewValue()), ipc::kFlagManual);
        });

        item.Children().Append(header);
        item.Children().Append(slider);
        body.Children().Append(item);
        SliderRow row;
        row.control = control;
        row.slider = slider;
        row.value = value;
        m_sliders.push_back(std::move(row));
    }

    // ---------------- talking to the tray app ----------------

    void MainWindow::Tick()
    {
        ULONGLONG now = GetTickCount64();
        if (!m_link.IsOpen())
        {
            if (now < m_nextOpen)
                return;
            m_nextOpen = now + 1000;
            if (!m_link.Open())
            {
                ShowNoApp();
                return;
            }
            m_snapshotSeq = m_previewSeq = 0;
            m_nextCheck = 0;
        }
        if (now >= m_nextCheck)
        {
            m_nextCheck = now + 500;
            if (!m_link.TrayAlive())
            {
                m_link.Close();
                ShowNoApp();
                return;
            }
            // Say hello on connect, and again if the tray app restarted or lost track of us.
            if (m_link.PanelWindow() != m_hwnd)
                m_link.Send(m_hwnd, Command::Hello, reinterpret_cast<intptr_t>(m_hwnd));
        }
        panelipc::Snapshot snapshot;
        if (m_link.ReadSnapshot(m_snapshotSeq, snapshot))
            ShowSnapshot(snapshot);
        uint32_t w = 0, h = 0;
        if (m_link.ReadPreview(m_previewSeq, m_frame, w, h) && m_state == ipc::CameraState::Streaming)
            ShowFrame(w, h);
    }

    void MainWindow::Send(Command command, int64_t a, int64_t b, int64_t c)
    {
        if (m_link.IsOpen())
            m_link.Send(m_hwnd, command, a, b, c);
    }

    void MainWindow::ShowNoApp()
    {
        if (m_noAppShown)
            return;
        m_noAppShown = true;
        m_state = ipc::CameraState::NoApp;
        Status().Severity(InfoBarSeverity::Warning);
        Status().Title(L"The camera app isn't running");
        Status().Message(L"Canon Old EOS Camera Driver runs in the tray and talks to the camera. This panel needs it.");
        Button start;
        start.Content(box_value(L"Start it"));
        start.Click([this](auto&&, auto&&) { StartTrayApp(); });
        Status().ActionButton(start);
        ClearPreview(L"Start the camera app to see the picture.");
        SetCameraCommands(false);
        m_resetButton.IsEnabled(false);
        m_updating = true;
        for (PropertyRow& row : m_properties)
        {
            if (row.combo)
            {
                row.combo.Items().Clear();
                row.values.clear();
                row.combo.PlaceholderText(L"Not available");
                row.combo.IsEnabled(false);
            }
            else
                row.value.Text(L"-");
        }
        for (SliderRow& row : m_sliders)
            row.slider.IsEnabled(false);
        m_updating = false;
        UpdateLayoutMode();
    }

    void MainWindow::StartTrayApp()
    {
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring exe = path;
        exe = exe.substr(0, exe.find_last_of(L'\\'));             // ...\panel
        exe = exe.substr(0, exe.find_last_of(L'\\') + 1) + L"CanonOldEosCamera.exe";
        std::wstring cmd = L"\"" + exe + L"\" --background";
        STARTUPINFOW si{ sizeof(si) };
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
        {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            Status().Severity(InfoBarSeverity::Informational);
            Status().Title(L"Starting the camera app");
            Status().Message(L"");
            Status().ActionButton(nullptr);
            m_nextOpen = 0;
        }
        else
        {
            Status().Message(L"It didn't start. Try reinstalling Canon Old EOS Camera Driver.");
        }
    }

    void MainWindow::ShowSnapshot(const panelipc::Snapshot& s)
    {
        using ipc::CameraState;
        m_noAppShown = false;
        bool stateChanged = s.state != m_state;
        m_state = s.state;
        bool connected = s.state == CameraState::Ready || s.state == CameraState::Streaming;

        InfoBarSeverity severity = InfoBarSeverity::Informational;
        std::wstring title, message;
        wchar_t buf[200];
        switch (s.state)
        {
        case CameraState::NoCamera:
            title = L"No camera";
            message = L"Connect a Canon EOS camera by USB and switch it on.";
            break;
        case CameraState::Connecting:
            title = L"Connecting to the camera";
            break;
        case CameraState::Ready:
            severity = InfoBarSeverity::Success;
            title = s.cameraName;
            message = s.virtualCamera ? L"Connected. The webcam is ready." : L"Connected, but the webcam isn't set up.";
            break;
        case CameraState::Streaming:
            severity = InfoBarSeverity::Success;
            title = s.cameraName;
            if (s.clientStreaming)
                swprintf_s(buf, L"Webcam in use, %.0f fps at %ux%u.", s.fps, s.outputWidth, s.outputHeight);
            else
                swprintf_s(buf, L"Live view, %.0f fps.", s.fps);
            message = buf;
            break;
        default:
            severity = InfoBarSeverity::Error;
            title = L"Camera error";
            break;
        }
        if (!s.status.empty())
            message += (message.empty() ? L"" : L" ") + s.status + (s.status.back() == L'.' ? L"" : L".");
        Status().Severity(severity);
        Status().Title(title);
        Status().Message(message);
        Status().ActionButton(nullptr);

        if (s.state != CameraState::Streaming)
        {
            const wchar_t* text = s.state == CameraState::NoCamera ? L"No camera connected."
                : s.state == CameraState::Connecting ? L"Connecting…"
                : s.state == CameraState::Ready ? L"Starting live view…"
                : L"No picture.";
            ClearPreview(text);
        }
        else if (!m_bitmap)
            ClearPreview(L"Waiting for the picture…");
        SetCameraCommands(connected);
        if (stateChanged && !connected)
            SelectMagnify(1);
        m_resetButton.IsEnabled(true);

        ULONGLONG now = GetTickCount64();
        m_updating = true;
        for (PropertyRow& row : m_properties)
        {
            const panelipc::Property* p = nullptr;
            for (const auto& q : s.properties)
                if (q.code == row.code)
                    p = &q;
            if (!row.combo)
            {
                row.value.Text(p && !p->display.empty() ? p->display : L"-");
                continue;
            }
            if (row.combo.IsDropDownOpen() || now < row.holdUntil)
                continue;
            std::vector<uint32_t> values;
            if (p)
                for (const auto& c : p->choices)
                    values.push_back(c.value);
            if (values != row.values)
            {
                row.values = values;
                auto items = row.combo.Items();
                items.Clear();
                if (p)
                    for (const auto& c : p->choices)
                        items.Append(box_value(c.label));
            }
            int selected = -1;
            if (p)
                for (size_t i = 0; i < row.values.size(); i++)
                    if (row.values[i] == p->value)
                        selected = static_cast<int>(i);
            row.combo.SelectedIndex(selected);
            row.combo.PlaceholderText(p ? p->display : L"Not available");
            row.combo.IsEnabled(connected && p && !p->readOnly && p->choices.size() > 1);
        }
        for (SliderRow& row : m_sliders)
        {
            const ipc::ControlState& c = s.controls[static_cast<size_t>(row.control)];
            bool usable = c.available && c.max > c.min;
            row.slider.IsEnabled(usable);
            if (!usable || now < row.holdUntil)
                continue;
            row.slider.Maximum(std::max<double>(c.max, row.slider.Minimum()));
            row.slider.Minimum(c.min);
            row.slider.Maximum(c.max);
            row.slider.StepFrequency(std::max<LONG>(c.step, 1));
            row.slider.SmallChange(std::max<LONG>(c.step, 1));
            row.slider.Value(c.value);
            row.value.Text(FormatControl(row.control, c.value));
        }
        m_updating = false;
        if (stateChanged)
            UpdateLayoutMode();
    }

    void MainWindow::SetCameraCommands(bool enabled)
    {
        TakePhotoButton().IsEnabled(enabled);
        AutofocusButton().IsEnabled(enabled);
        FlashButton().IsEnabled(enabled);
        for (auto group : { FocusGroup(), MagnifyGroup() })
            for (UIElement const& child : group.Children())
                if (auto control = child.try_as<Control>())
                    control.IsEnabled(enabled);
    }

    // ---------------- live view ----------------

    void MainWindow::ShowFrame(uint32_t width, uint32_t height)
    {
        if (!m_bitmap || width != m_bitmapWidth || height != m_bitmapHeight)
        {
            m_bitmap = WriteableBitmap(static_cast<int32_t>(width), static_cast<int32_t>(height));
            m_bitmapWidth = width;
            m_bitmapHeight = height;
            Preview().Source(m_bitmap);
            Placeholder().Visibility(Visibility::Collapsed);
            double aspect = static_cast<double>(width) / height;
            if (std::abs(aspect - m_aspect) > 0.01)
            {
                m_aspect = aspect;
                UpdateLayoutMode();
            }
        }
        auto buffer = m_bitmap.PixelBuffer();
        std::memcpy(buffer.data(), m_frame.data(), std::min<size_t>(buffer.Length(), m_frame.size()));
        m_bitmap.Invalidate();
    }

    void MainWindow::ClearPreview(const wchar_t* text)
    {
        if (m_bitmap)
        {
            Preview().Source(nullptr);
            m_bitmap = nullptr;
            m_bitmapWidth = m_bitmapHeight = 0;
        }
        PlaceholderText().Text(text);
        Placeholder().Visibility(Visibility::Visible);
    }

    // ---------------- commands ----------------

    void MainWindow::OnPreviewTapped(IInspectable const&, Input::TappedRoutedEventArgs const&)
    {
        if (m_state == ipc::CameraState::Streaming)
            Send(Command::AutoFocus);
    }

    void MainWindow::OnTakePhoto(IInspectable const&, RoutedEventArgs const&)
    {
        Send(Command::TakePhoto);
    }

    void MainWindow::OnAutofocus(IInspectable const&, RoutedEventArgs const&)
    {
        Send(Command::AutoFocus);
    }

    void MainWindow::OnFocusStep(IInspectable const& sender, RoutedEventArgs const&)
    {
        if (int step = TagNumber(sender))
            Send(Command::FocusStep, step);
    }

    void MainWindow::OnMagnify(IInspectable const& sender, RoutedEventArgs const&)
    {
        int magnification = TagNumber(sender);
        SelectMagnify(magnification);
        Send(Command::Magnify, magnification);
    }

    void MainWindow::OnFlash(IInspectable const&, RoutedEventArgs const&)
    {
        Send(Command::PopupFlash);
    }

    void MainWindow::SelectMagnify(int magnification)
    {
        Magnify1().IsChecked(magnification == 1);
        Magnify5().IsChecked(magnification == 5);
        Magnify10().IsChecked(magnification == 10);
    }

    // ---------------- responsive layout ----------------

    void MainWindow::OnRootSizeChanged(IInspectable const&, SizeChangedEventArgs const&)
    {
        UpdateLayoutMode();
    }

    void MainWindow::UpdateLayoutMode()
    {
        double width = Root().ActualWidth();
        double height = Root().ActualHeight() - AppTitleBar().ActualHeight();
        if (width <= 0 || height <= 0)
            return;
        const double margin = width < kNarrowWidth ? 12 : 24;
        const double top = 4;
        const double aspect = m_aspect;
        auto body = Body();
        body.RowDefinitions().Clear();
        body.ColumnDefinitions().Clear();
        body.RowSpacing(0);
        body.ColumnSpacing(0);
        body.Padding({ margin, top, 0, 0 });
        PaneStack().Padding({ 0, 0, margin, margin });

        double paneWidth = 0;
        bool wide = width >= kWideMinWidth && width >= height * 1.25;
        if (wide)
        {
            // Landscape: live view on the left, as big as the height allows, settings on the right.
            PlaceHero(false);
            // On a big window leave room for two card columns; the live view still gets most of the width.
            double paneMin = width >= 1500 ? 2 * kCardMinWidth + kCardSpacing : kPaneMinWidth;
            double heroMax = std::min(width * 0.64, width - 2 * margin - margin - paneMin);
            double heroMin = std::min(width * 0.4, heroMax);
            double guess = std::clamp(height * aspect * 0.8, heroMin, heroMax);
            double chrome = MeasureHeight(Status(), guess) + MeasureHeight(Commands(), guess) + 2 * 12 + top + margin;
            double available = std::max(120.0, height - chrome);
            double heroWidth = std::clamp(available * aspect, heroMin, heroMax);
            double previewHeight = std::min(available, heroWidth / aspect);

            ColumnDefinition heroColumn, paneColumn;
            heroColumn.Width(GridLengthHelper::FromPixels(heroWidth));
            paneColumn.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
            body.ColumnDefinitions().Append(heroColumn);
            body.ColumnDefinitions().Append(paneColumn);
            body.ColumnSpacing(margin);
            Grid::SetRow(Hero(), 0);
            Grid::SetColumn(Hero(), 0);
            Grid::SetRow(PaneScroll(), 0);
            Grid::SetColumn(PaneScroll(), 1);
            Hero().Margin({ 0, 0, 0, margin });
            PreviewFrame().Height(previewHeight);
            PreviewFrame().Width(std::min(heroWidth, previewHeight * aspect));
            paneWidth = width - margin - heroWidth - margin - margin;
        }
        else
        {
            // Portrait or small: live view on top. Keep it pinned while the settings scroll underneath if there's
            // room for both, otherwise scroll everything together.
            double inner = width - 2 * margin;
            double chrome = MeasureHeight(Status(), inner) + MeasureHeight(Commands(), inner) + 2 * 12;
            double previewHeight = std::min(inner / aspect, height * 0.42);
            double left = height - top - (chrome + previewHeight) - 12;
            bool pinned = left >= std::max(280.0, height * 0.4);
            if (!pinned)
                previewHeight = std::min(inner / aspect, height * 0.6);
            PreviewFrame().Height(previewHeight);
            PreviewFrame().Width(previewHeight * aspect);

            RowDefinition heroRow, paneRow;
            heroRow.Height(GridLengthHelper::Auto());
            paneRow.Height(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
            if (pinned)
            {
                PlaceHero(false);
                body.RowDefinitions().Append(heroRow);
                body.RowDefinitions().Append(paneRow);
                body.RowSpacing(12);
                Grid::SetRow(Hero(), 0);
                Grid::SetColumn(Hero(), 0);
                Grid::SetRow(PaneScroll(), 1);
                Hero().Margin({ 0, 0, margin, 0 });
            }
            else
            {
                PlaceHero(true);
                body.RowDefinitions().Append(paneRow);
                Hero().Margin({ 0, 0, 0, 0 });
                Grid::SetRow(PaneScroll(), 0);
            }
            Grid::SetColumn(PaneScroll(), 0);
            paneWidth = inner;
        }

        int columns = std::clamp(static_cast<int>((paneWidth + kCardSpacing) / (kCardMinWidth + kCardSpacing)), 1,
            static_cast<int>(m_cards.size()));
        LayoutCards(columns);
        CardGrid().Width(std::max(0.0, std::min(paneWidth, columns * kCardMaxWidth + (columns - 1) * kCardSpacing)));
    }

    void MainWindow::PlaceHero(bool inScroll)
    {
        if (inScroll == m_heroInScroll)
            return;
        uint32_t index = 0;
        if (m_heroInScroll)
        {
            if (PaneStack().Children().IndexOf(Hero(), index))
                PaneStack().Children().RemoveAt(index);
            Body().Children().Append(Hero());
        }
        else
        {
            if (Body().Children().IndexOf(Hero(), index))
                Body().Children().RemoveAt(index);
            PaneStack().Children().InsertAt(0, Hero());
        }
        m_heroInScroll = inScroll;
    }

    void MainWindow::LayoutCards(int columns)
    {
        if (columns == static_cast<int>(m_columns.size()))
            return;
        for (auto& column : m_columns)
            column.Children().Clear();
        m_columns.clear();
        auto grid = CardGrid();
        grid.Children().Clear();
        grid.ColumnDefinitions().Clear();
        for (int i = 0; i < columns; i++)
        {
            ColumnDefinition definition;
            definition.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
            grid.ColumnDefinitions().Append(definition);
            StackPanel column;
            column.Spacing(kCardSpacing);
            Grid::SetColumn(column, i);
            grid.Children().Append(column);
            m_columns.push_back(column);
        }
        // Each card goes to the column that is shortest so far, in reading order.
        std::vector<double> heights(columns, 0);
        for (const Card& card : m_cards)
        {
            size_t shortest = std::min_element(heights.begin(), heights.end()) - heights.begin();
            m_columns[shortest].Children().Append(card.element);
            heights[shortest] += card.weight;
        }
    }
}
