// Live-view JPEG -> cropped/zoomed/scaled NV12 for the virtual camera (plus a BGRA copy for the panel preview).
#pragma once
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cstdint>
#include <vector>
#include "../common/ColorConvert.h"

struct PipelineSettings
{
    int zoom = 100;   // percent, 100..400
    int pan = 0;      // -100..100
    int tilt = 0;     // -100..100
    color::Adjust adjust;
};

class FramePipeline
{
public:
    HRESULT Initialize();
    // Decodes and renders one frame. nv12 receives width*height*3/2 bytes; bgra (optional) width*height*4.
    HRESULT Process(const std::vector<uint8_t>& jpeg, uint32_t width, uint32_t height, const PipelineSettings& settings,
        std::vector<uint8_t>& nv12, std::vector<uint8_t>* bgra);
    uint32_t SourceWidth() const { return m_srcW; }
    uint32_t SourceHeight() const { return m_srcH; }

private:
    Microsoft::WRL::ComPtr<IWICImagingFactory> m_factory;
    std::vector<uint8_t> m_bgra;
    uint32_t m_srcW = 0, m_srcH = 0;
};
