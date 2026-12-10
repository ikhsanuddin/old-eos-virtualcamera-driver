#include "ControlPanel.h"
#include "../ptp/EosValues.h"
#include <commctrl.h>
#include <windowsx.h>
#include <algorithm>
#include <cstdio>

using namespace eos;
using ipc::Control;

namespace
{
    constexpr wchar_t kPanelClass[] = L"CanonOldEosCamera.Panel";
    constexpr UINT_PTR kPreviewTimer = 1;

    enum : int
    {
        IdAutoFocus = 100,
        IdFocusFirst = 101, // 101..106 = -3,-2,-1,+1,+2,+3
        IdTakePhoto = 110,
        IdFlash = 111,
        IdMagnify1 = 120,
        IdMagnify5 = 121,
        IdMagnify10 = 122,
        IdResetImage = 130,
        IdComboFirst = 1000,
    };

    struct RowDef
    {
        const wchar_t* header; // starts a new group when not null
        uint32_t code;
        bool editable;
    };

    const RowDef kRowDefs[] = {
        { L"Exposure", prop::AutoExposureMode, false },
        { nullptr, prop::Aperture, true },
        { nullptr, prop::ShutterSpeed, true },
        { nullptr, prop::ISOSpeed, true },
        { nullptr, prop::ExpCompensation, true },
        { nullptr, prop::MeteringMode, true },
        { nullptr, prop::AEB, true },
        { L"Color", prop::WhiteBalance, true },
        { nullptr, prop::WhiteBalanceAdjustA, true },
        { nullptr, prop::WhiteBalanceAdjustB, true },
        { nullptr, prop::PictureStyle, true },
        { nullptr, prop::AloMode, true },
        { nullptr, prop::ColorSpace, true },
        { L"Focus && drive", prop::FocusMode, false },
        { nullptr, prop::LvAfSystem, true },
        { nullptr, prop::DriveMode, true },
        { nullptr, prop::QuickReviewTime, true },
        { L"Camera", prop::LensName, false },
        { nullptr, prop::BatteryPower, false },
        { nullptr, prop::AvailableShots, false },
        { nullptr, prop::ShutterCounter, false },
        { nullptr, prop::CaptureDestination, false },
    };

    std::wstring SliderText(Control c, LONG v)
    {
        wchar_t buf[32];
        if (c == Control::Zoom)
            swprintf_s(buf, L"%.1fx", v / 100.0);
        else
            swprintf_s(buf, L"%ld", v);
        return buf;
    }
}

HWND ControlPanel::Make(const wchar_t* cls, const wchar_t* text, DWORD style, int id)
{
    HWND h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, m_hwnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), FALSE);
    return h;
}

void ControlPanel::Create()
{
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kPanelClass;
    wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);

    m_dpi = static_cast<int>(GetDpiForSystem());
    NONCLIENTMETRICSW ncm{ sizeof(ncm) };
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    m_font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW bold = ncm.lfMessageFont;
    bold.lfWeight = FW_SEMIBOLD;
    m_bold = CreateFontIndirectW(&bold);

    RECT rc{ 0, 0, S(1080), S(716) };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRectEx(&rc, style, FALSE, 0);
    m_hwnd = CreateWindowExW(0, kPanelClass, L"Canon Old EOS Camera Driver", style, CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, GetModuleHandleW(nullptr), this);

    m_status = Make(WC_STATICW, L"", SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS);
    SendMessageW(m_status, WM_SETFONT, reinterpret_cast<WPARAM>(m_bold), FALSE);

    const wchar_t* focusLabels[] = { L"<<<", L"<<", L"<", L">", L">>", L">>>" };
    m_buttons.push_back(Make(WC_BUTTONW, L"Autofocus", BS_PUSHBUTTON, IdAutoFocus));
    for (int i = 0; i < 6; i++)
        m_buttons.push_back(Make(WC_BUTTONW, focusLabels[i], BS_PUSHBUTTON, IdFocusFirst + i));
    m_buttons.push_back(Make(WC_BUTTONW, L"Take photo", BS_PUSHBUTTON, IdTakePhoto));
    m_buttons.push_back(Make(WC_BUTTONW, L"Pop-up flash", BS_PUSHBUTTON, IdFlash));
    m_headers.push_back(Make(WC_STATICW, L"Live view magnify:", SS_LEFT));
    m_buttons.push_back(Make(WC_BUTTONW, L"1x", BS_PUSHBUTTON, IdMagnify1));
    m_buttons.push_back(Make(WC_BUTTONW, L"5x", BS_PUSHBUTTON, IdMagnify5));
    m_buttons.push_back(Make(WC_BUTTONW, L"10x", BS_PUSHBUTTON, IdMagnify10));
    m_buttons.push_back(Make(WC_BUTTONW, L"Reset image", BS_PUSHBUTTON, IdResetImage));

    m_sliders = {
        { Control::Zoom, L"Zoom" }, { Control::Pan, L"Pan" }, { Control::Tilt, L"Tilt" },
        { Control::Brightness, L"Brightness" }, { Control::Contrast, L"Contrast" }, { Control::Saturation, L"Saturation" },
    };
    for (auto& s : m_sliders)
    {
        s.label = Make(WC_STATICW, s.name, SS_LEFT);
        s.bar = Make(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP);
        s.value = Make(WC_STATICW, L"", SS_LEFT);
        ipc::ControlState d = ipc::DefaultControl(s.control);
        SendMessageW(s.bar, TBM_SETRANGEMIN, FALSE, d.min);
        SendMessageW(s.bar, TBM_SETRANGEMAX, TRUE, d.max);
        SendMessageW(s.bar, TBM_SETPAGESIZE, 0, std::max<LONG>(1, (d.max - d.min) / 20));
        SendMessageW(s.bar, TBM_SETPOS, TRUE, d.value);
    }

    int index = 0;
    for (const auto& def : kRowDefs)
    {
        if (def.header)
        {
            HWND h = Make(WC_STATICW, def.header, SS_LEFT);
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(m_bold), FALSE);
            m_headers.push_back(h);
        }
        PropRow row;
        row.code = def.code;
        row.editable = def.editable;
        const wchar_t* name = PropertyName(def.code);
        row.label = Make(WC_STATICW, name ? name : L"", SS_LEFT);
        if (def.editable)
            row.combo = Make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IdComboFirst + index);
        else
            row.value = Make(WC_STATICW, L"—", SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS);
        m_rows.push_back(row);
        index++;
    }
    Layout();
}

void ControlPanel::Layout()
{
    const int x0 = S(12);
    m_previewRect = { x0, S(12), x0 + S(640), S(12) + S(360) };
    MoveWindow(m_status, x0, S(380), S(640), S(22), FALSE);

    // Focus / capture row
    int x = x0, y = S(410), h = S(28);
    size_t b = 0;
    MoveWindow(m_buttons[b++], x, y, S(96), h, FALSE);
    x += S(102);
    for (int i = 0; i < 6; i++, x += S(46))
        MoveWindow(m_buttons[b++], x, y, S(42), h, FALSE);
    x += S(10);
    MoveWindow(m_buttons[b++], x, y, S(100), h, FALSE);
    x += S(106);
    MoveWindow(m_buttons[b++], x, y, S(100), h, FALSE);

    // Magnify row
    y = S(446);
    MoveWindow(m_headers[0], x0, y + S(6), S(120), S(20), FALSE);
    x = x0 + S(124);
    for (int i = 0; i < 3; i++, x += S(52))
        MoveWindow(m_buttons[b++], x, y, S(48), h, FALSE);
    MoveWindow(m_buttons[b++], x0 + S(540), y, S(100), h, FALSE);

    // Software image sliders
    y = S(488);
    for (auto& s : m_sliders)
    {
        MoveWindow(s.label, x0, y + S(5), S(90), S(20), FALSE);
        MoveWindow(s.bar, x0 + S(92), y, S(480), S(28), FALSE);
        MoveWindow(s.value, x0 + S(580), y + S(5), S(60), S(20), FALSE);
        y += S(34);
    }

    // Camera properties column
    const int cx = S(672);
    y = S(8);
    size_t header = 1;
    for (size_t i = 0; i < m_rows.size(); i++)
    {
        if (kRowDefs[i].header)
        {
            if (i)
                y += S(6);
            MoveWindow(m_headers[header++], cx, y + S(4), S(390), S(20), FALSE);
            y += S(24);
        }
        PropRow& r = m_rows[i];
        MoveWindow(r.label, cx, y + S(4), S(170), S(20), FALSE);
        if (r.combo)
            MoveWindow(r.combo, cx + S(172), y, S(220), S(320), FALSE);
        else
            MoveWindow(r.value, cx + S(172), y + S(4), S(220), S(20), FALSE);
        y += S(26);
    }
}

void ControlPanel::Show()
{
    if (!m_hwnd)
        Create();
    ShowWindow(m_hwnd, IsIconic(m_hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(m_hwnd);
    m_service.SetPreview(true);
    SetTimer(m_hwnd, kPreviewTimer, 40, nullptr);
    m_serial = 0;
    Refresh();
}

void ControlPanel::Hide()
{
    if (!m_hwnd)
        return;
    KillTimer(m_hwnd, kPreviewTimer);
    ShowWindow(m_hwnd, SW_HIDE);
    m_service.SetPreview(false);
}

void ControlPanel::Refresh()
{
    if (!Visible())
        return;
    ServiceSnapshot s = m_service.Snapshot();
    if (s.serial == m_serial)
        return;
    m_serial = s.serial;
    m_updating = true;

    std::wstring status;
    wchar_t buf[160];
    switch (s.state)
    {
    case ipc::CameraState::NoCamera: status = L"No camera. Connect a Canon EOS camera by USB and switch it on"; break;
    case ipc::CameraState::Connecting: status = L"Connecting to the camera…"; break;
    case ipc::CameraState::Ready:
        status = s.cameraName + (s.virtualCamera ? L" connected, webcam ready" : L" connected");
        break;
    case ipc::CameraState::Streaming:
        swprintf_s(buf, L"%ls: live view %.0f fps, %ls (%ux%u)", s.cameraName.c_str(), s.fps,
            s.clientStreaming ? L"webcam in use" : L"preview", s.outputWidth, s.outputHeight);
        status = buf;
        break;
    default: status = L"Camera error"; break;
    }
    if (!s.status.empty())
        status += L". " + s.status;
    SetWindowTextW(m_status, status.c_str());

    auto find = [&](uint32_t code) -> const Property* {
        for (const auto& p : s.properties)
            if (p.code == code)
                return &p;
        return nullptr;
    };
    for (auto& r : m_rows)
    {
        const Property* p = find(r.code);
        if (r.value)
        {
            SetWindowTextW(r.value, p ? FormatProperty(*p).c_str() : L"—");
            continue;
        }
        std::vector<uint32_t> items;
        if (p)
            items = p->allowed.empty() ? std::vector<uint32_t>{ p->value } : p->allowed;
        if (items != r.items)
        {
            SendMessageW(r.combo, CB_RESETCONTENT, 0, 0);
            for (uint32_t v : items)
            {
                LRESULT idx = SendMessageW(r.combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(FormatValue(r.code, v).c_str()));
                SendMessageW(r.combo, CB_SETITEMDATA, idx, v);
            }
            r.items = items;
        }
        int sel = -1;
        if (p)
            for (size_t i = 0; i < items.size(); i++)
                if (items[i] == p->value)
                    sel = static_cast<int>(i);
        SendMessageW(r.combo, CB_SETCURSEL, sel, 0);
        EnableWindow(r.combo, p && !p->readOnly && p->allowed.size() > 1);
    }

    if (!m_dragging)
    {
        for (auto& sl : m_sliders)
        {
            const ipc::ControlState& st = s.controls[static_cast<uint32_t>(sl.control)];
            SendMessageW(sl.bar, TBM_SETPOS, TRUE, st.value);
            SetWindowTextW(sl.value, SliderText(sl.control, st.value).c_str());
        }
    }
    bool connected = s.state == ipc::CameraState::Ready || s.state == ipc::CameraState::Streaming;
    for (HWND btn : m_buttons)
    {
        int id = GetDlgCtrlID(btn);
        EnableWindow(btn, id == IdResetImage || connected);
    }
    m_updating = false;
}

void ControlPanel::UpdatePreview()
{
    if (m_service.Preview(m_preview, m_previewW, m_previewH, m_previewSeq))
        InvalidateRect(m_hwnd, &m_previewRect, FALSE);
}

void ControlPanel::Paint()
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(m_hwnd, &ps);
    RECT r = m_previewRect;
    HBRUSH black = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    if (!m_preview.empty() && m_previewW && m_previewH)
    {
        int rw = r.right - r.left, rh = r.bottom - r.top;
        int dw = rw, dh = static_cast<int>(static_cast<int64_t>(rw) * m_previewH / m_previewW);
        if (dh > rh)
        {
            dh = rh;
            dw = static_cast<int>(static_cast<int64_t>(rh) * m_previewW / m_previewH);
        }
        int dx = r.left + (rw - dw) / 2, dy = r.top + (rh - dh) / 2;
        if (dw < rw || dh < rh)
            FillRect(dc, &r, black);
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = static_cast<LONG>(m_previewW);
        bi.bmiHeader.biHeight = -static_cast<LONG>(m_previewH);
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchDIBits(dc, dx, dy, dw, dh, 0, 0, static_cast<int>(m_previewW), static_cast<int>(m_previewH), m_preview.data(), &bi,
            DIB_RGB_COLORS, SRCCOPY);
    }
    else
    {
        FillRect(dc, &r, black);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(170, 170, 170));
        HGDIOBJ old = SelectObject(dc, m_font);
        DrawTextW(dc, L"No live view", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, old);
    }
    EndPaint(m_hwnd, &ps);
}

void ControlPanel::OnCommand(int id, int code, HWND ctl)
{
    if (id == IdAutoFocus)
        m_service.AutoFocus();
    else if (id >= IdFocusFirst && id < IdFocusFirst + 6)
    {
        static const int steps[] = { -3, -2, -1, 1, 2, 3 };
        m_service.FocusStep(steps[id - IdFocusFirst]);
    }
    else if (id == IdTakePhoto)
        m_service.TakePhoto();
    else if (id == IdFlash)
        m_service.Post([](EosCamera& cam) { if (cam.IsConnected()) cam.PopupFlash(); });
    else if (id >= IdMagnify1 && id <= IdMagnify10)
    {
        uint32_t mag = id == IdMagnify1 ? 1 : id == IdMagnify5 ? 5 : 10;
        m_service.Post([mag](EosCamera& cam) { if (cam.IsConnected() && cam.InLiveView()) cam.SetLiveViewZoom(mag); });
    }
    else if (id == IdResetImage)
    {
        for (const auto& s : m_sliders)
            m_service.SetControl(s.control, ipc::DefaultControl(s.control).def, ipc::kFlagManual);
    }
    else if (id >= IdComboFirst && id < IdComboFirst + static_cast<int>(m_rows.size()) && code == CBN_SELCHANGE && !m_updating)
    {
        PropRow& r = m_rows[id - IdComboFirst];
        LRESULT sel = SendMessageW(ctl, CB_GETCURSEL, 0, 0);
        if (sel >= 0)
        {
            uint32_t value = static_cast<uint32_t>(SendMessageW(ctl, CB_GETITEMDATA, sel, 0));
            uint32_t code32 = r.code;
            m_service.Post([code32, value](EosCamera& cam) {
                if (cam.IsConnected())
                    cam.SetProperty(code32, value);
                cam.PollEvents();
            });
        }
    }
}

void ControlPanel::OnScroll(HWND bar, int code)
{
    for (auto& s : m_sliders)
    {
        if (s.bar != bar)
            continue;
        if (code == TB_THUMBTRACK)
            m_dragging = true;
        else if (code == TB_ENDTRACK)
            m_dragging = false;
        LONG pos = static_cast<LONG>(SendMessageW(bar, TBM_GETPOS, 0, 0));
        SetWindowTextW(s.value, SliderText(s.control, pos).c_str());
        if (code != TB_ENDTRACK)
            m_service.SetControl(s.control, pos, ipc::kFlagManual);
        return;
    }
}

LRESULT CALLBACK ControlPanel::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    ControlPanel* self = nullptr;
    if (msg == WM_NCCREATE)
    {
        self = static_cast<ControlPanel*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    else
        self = reinterpret_cast<ControlPanel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->Handle(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT ControlPanel::Handle(UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_COMMAND:
        OnCommand(LOWORD(wp), HIWORD(wp), reinterpret_cast<HWND>(lp));
        return 0;
    case WM_HSCROLL:
        OnScroll(reinterpret_cast<HWND>(lp), LOWORD(wp));
        return 0;
    case WM_TIMER:
        if (wp == kPreviewTimer)
            UpdatePreview();
        return 0;
    case WM_PAINT:
        Paint();
        return 0;
    case WM_LBUTTONDOWN:
    {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (PtInRect(&m_previewRect, pt))
            m_service.AutoFocus();
        return 0;
    }
    case WM_CLOSE:
        Hide();
        return 0;
    case WM_DESTROY:
        KillTimer(m_hwnd, kPreviewTimer);
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}
