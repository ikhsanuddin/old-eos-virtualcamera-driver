// The control panel window: live preview, focus and AF buttons, every camera property, software image sliders.
#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include "CameraService.h"

class ControlPanel
{
public:
    explicit ControlPanel(CameraService& service) : m_service(service) {}
    void Show();
    void Hide();
    bool Visible() const { return m_hwnd && IsWindowVisible(m_hwnd); }
    void Refresh(); // call when the service snapshot changed
    HWND Window() const { return m_hwnd; }

private:
    struct PropRow
    {
        uint32_t code = 0;
        bool editable = false;
        HWND label = nullptr;
        HWND combo = nullptr;
        HWND value = nullptr;
        std::vector<uint32_t> items;
    };
    struct SliderRow
    {
        ipc::Control control;
        const wchar_t* name;
        HWND label = nullptr;
        HWND bar = nullptr;
        HWND value = nullptr;
    };

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    void Create();
    void Layout();
    void OnCommand(int id, int code, HWND ctl);
    void OnScroll(HWND bar, int code);
    void Paint();
    void UpdatePreview();
    int S(int v) const { return MulDiv(v, m_dpi, 96); }
    HWND Make(const wchar_t* cls, const wchar_t* text, DWORD style, int id = 0);

    CameraService& m_service;
    HWND m_hwnd = nullptr;
    HFONT m_font = nullptr;
    HFONT m_bold = nullptr;
    int m_dpi = 96;
    HWND m_status = nullptr;
    std::vector<HWND> m_buttons;
    std::vector<PropRow> m_rows;
    std::vector<SliderRow> m_sliders;
    std::vector<HWND> m_headers;
    RECT m_previewRect{};
    std::vector<uint8_t> m_preview;
    uint32_t m_previewW = 0, m_previewH = 0;
    uint64_t m_previewSeq = 0;
    uint64_t m_serial = 0;
    bool m_dragging = false;
    bool m_updating = false;
};
