// Produces output frames for one stream: the camera's NV12 frame from shared memory,
// scaled/converted to the negotiated format, or a placeholder card when no frame is available.
#pragma once
#include "Common.h"
#include <string>
#include <vector>

class FrameRenderer
{
public:
    void SetFormat(const GUID& subtype, uint32_t width, uint32_t height);

    // Pulls a newer camera frame if one is available. Returns true when a new frame arrived.
    bool Poll();
    bool Live() const { return m_live; }

    // Writes the current image into a locked buffer.
    HRESULT Render(BYTE* scan0, LONG pitch, DWORD capacity);

    static DWORD FrameBytes(const GUID& subtype, uint32_t width, uint32_t height);

private:
    void EnsurePlaceholder();
    HRESULT WriteNv12(const uint8_t* y, const uint8_t* uv, uint32_t sw, uint32_t sh, BYTE* scan0, LONG pitch, DWORD capacity);

    GUID m_subtype = MFVideoFormat_NV12;
    uint32_t m_width = 0, m_height = 0;

    bool m_live = false;
    LONG64 m_seq = -1;
    std::vector<uint8_t> m_frame;
    uint32_t m_frameWidth = 0, m_frameHeight = 0;
    ULONGLONG m_lastFrameTick = 0;

    std::vector<uint8_t> m_placeholder;
    std::wstring m_placeholderKey;
};
