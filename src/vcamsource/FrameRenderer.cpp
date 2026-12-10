#include "FrameRenderer.h"
#include "SharedChannel.h"
#include "../common/ColorConvert.h"
#include <algorithm>

DWORD FrameRenderer::FrameBytes(const GUID& subtype, uint32_t width, uint32_t height)
{
    if (subtype == MFVideoFormat_RGB32)
        return width * height * 4;
    if (subtype == MFVideoFormat_YUY2)
        return width * height * 2;
    return width * height * 3 / 2;
}

void FrameRenderer::SetFormat(const GUID& subtype, uint32_t width, uint32_t height)
{
    m_subtype = subtype;
    m_width = width;
    m_height = height;
    m_placeholderKey.clear();
}

bool FrameRenderer::Poll()
{
    SharedChannel& ch = SharedChannel::Instance();
    if (ch.State() != ipc::CameraState::Streaming)
    {
        m_live = false;
        return false;
    }
    uint32_t w = 0, h = 0;
    if (ch.CopyFrame(m_seq, m_frame, w, h))
    {
        m_frameWidth = w;
        m_frameHeight = h;
        m_lastFrameTick = GetTickCount64();
        m_live = true;
        return true;
    }
    // Keep showing the last frame through short hiccups; fall back to the card after 3 s.
    if (m_live && GetTickCount64() - m_lastFrameTick > 3000)
        m_live = false;
    return false;
}

HRESULT FrameRenderer::Render(BYTE* scan0, LONG pitch, DWORD capacity)
{
    if (m_width == 0 || m_height == 0)
        return MF_E_NOT_INITIALIZED;
    if (m_live && !m_frame.empty())
    {
        const uint8_t* y = m_frame.data();
        const uint8_t* uv = y + static_cast<size_t>(m_frameWidth) * m_frameHeight;
        return WriteNv12(y, uv, m_frameWidth, m_frameHeight, scan0, pitch, capacity);
    }
    EnsurePlaceholder();
    const uint8_t* y = m_placeholder.data();
    const uint8_t* uv = y + static_cast<size_t>(m_width) * m_height;
    return WriteNv12(y, uv, m_width, m_height, scan0, pitch, capacity);
}

HRESULT FrameRenderer::WriteNv12(const uint8_t* y, const uint8_t* uv, uint32_t sw, uint32_t sh, BYTE* scan0, LONG pitch, DWORD capacity)
{
    const LONG absPitch = pitch < 0 ? -pitch : pitch;
    if (m_subtype == MFVideoFormat_NV12)
    {
        if (pitch <= 0 || static_cast<uint64_t>(absPitch) * m_height * 3 / 2 > capacity)
            return MF_E_BUFFERTOOSMALL;
        color::Nv12Scale(y, static_cast<int>(sw), uv, static_cast<int>(sw), static_cast<int>(sw), static_cast<int>(sh),
            scan0, pitch, scan0 + static_cast<size_t>(pitch) * m_height, pitch, static_cast<int>(m_width), static_cast<int>(m_height));
        return S_OK;
    }
    if (m_subtype == MFVideoFormat_RGB32)
    {
        color::Nv12ToBgra(y, static_cast<int>(sw), uv, static_cast<int>(sw), static_cast<int>(sw), static_cast<int>(sh),
            scan0, pitch, static_cast<int>(m_width), static_cast<int>(m_height));
        return S_OK;
    }
    if (m_subtype == MFVideoFormat_YUY2)
    {
        color::Nv12ToYuy2(y, static_cast<int>(sw), uv, static_cast<int>(sw), static_cast<int>(sw), static_cast<int>(sh),
            scan0, pitch, static_cast<int>(m_width), static_cast<int>(m_height));
        return S_OK;
    }
    return MF_E_INVALIDMEDIATYPE;
}

void FrameRenderer::EnsurePlaceholder()
{
    SharedChannel& ch = SharedChannel::Instance();
    ipc::CameraState state = ch.State();
    ipc::Shared* s = ch.Get();

    std::wstring title = L"Canon EOS";
    std::wstring subtitle;
    if (s && state != ipc::CameraState::NoApp && s->cameraName[0])
        title.assign(s->cameraName, wcsnlen(s->cameraName, _countof(s->cameraName)));
    switch (state)
    {
    case ipc::CameraState::NoApp: subtitle = L"Canon Old EOS Camera Driver is not running"; break;
    case ipc::CameraState::NoCamera: subtitle = L"Camera disconnected. Connect it and switch it on"; break;
    case ipc::CameraState::Connecting: subtitle = L"Connecting to the camera…"; break;
    case ipc::CameraState::Error: subtitle = L"Camera error"; break;
    default: subtitle = L"Starting live view…"; break;
    }
    if (s && state != ipc::CameraState::NoApp && s->statusText[0])
        subtitle.assign(s->statusText, wcsnlen(s->statusText, _countof(s->statusText)));

    std::wstring key = std::to_wstring(m_width) + L"x" + std::to_wstring(m_height) + L"|" + title + L"|" + subtitle;
    if (key == m_placeholderKey && !m_placeholder.empty())
        return;
    m_placeholderKey = key;

    const int w = static_cast<int>(m_width), h = static_cast<int>(m_height);
    m_placeholder.assign(static_cast<size_t>(w) * h * 3 / 2, 0);
    memset(m_placeholder.data(), 24, static_cast<size_t>(w) * h);
    memset(m_placeholder.data() + static_cast<size_t>(w) * h, 128, static_cast<size_t>(w) * h / 2);

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!bmp || !bits)
    {
        if (dc)
            DeleteDC(dc);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    RECT rc{ 0, 0, w, h };
    HBRUSH bg = CreateSolidBrush(RGB(22, 24, 28));
    FillRect(dc, &rc, bg);
    DeleteObject(bg);

    // Simple camera glyph above the text.
    int gw = h / 7, gh = h / 10;
    int gx = (w - gw) / 2, gy = h / 2 - h / 6 - gh;
    HPEN pen = CreatePen(PS_SOLID, (std::max)(2, h / 240), RGB(120, 126, 136));
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, gx, gy, gx + gw, gy + gh, gh / 4, gh / 4);
    Ellipse(dc, gx + gw / 2 - gh / 3, gy + gh / 2 - gh / 3, gx + gw / 2 + gh / 3, gy + gh / 2 + gh / 3);
    Rectangle(dc, gx + gw / 5, gy - gh / 6, gx + gw / 5 + gw / 5, gy);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(pen);

    SetBkMode(dc, TRANSPARENT);
    HFONT big = CreateFontW(-(h / 14), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT smallFont = CreateFontW(-(h / 28), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, big);
    SetTextColor(dc, RGB(236, 236, 238));
    RECT r1{ 0, h / 2 - h / 7, w, h / 2 };
    DrawTextW(dc, title.c_str(), -1, &r1, DT_CENTER | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, smallFont);
    SetTextColor(dc, RGB(160, 166, 176));
    RECT r2{ w / 20, h / 2 + h / 40, w - w / 20, h / 2 + h / 6 };
    DrawTextW(dc, subtitle.c_str(), -1, &r2, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, oldFont);
    DeleteObject(big);
    DeleteObject(smallFont);
    GdiFlush();

    color::BgraToNv12(static_cast<const uint8_t*>(bits), w * 4, w, h, m_placeholder.data(), w,
        m_placeholder.data() + static_cast<size_t>(w) * h, w);

    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}
