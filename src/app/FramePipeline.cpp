#include "FramePipeline.h"
#include <algorithm>

using Microsoft::WRL::ComPtr;

HRESULT FramePipeline::Initialize()
{
    return CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_factory));
}

HRESULT FramePipeline::Process(const std::vector<uint8_t>& jpeg, uint32_t width, uint32_t height, const PipelineSettings& s,
    std::vector<uint8_t>& nv12, std::vector<uint8_t>* bgra)
{
    if (!m_factory)
        return E_NOT_VALID_STATE;
    if (jpeg.empty() || width < 2 || height < 2)
        return E_INVALIDARG;

    ComPtr<IWICStream> stream;
    HRESULT hr = m_factory->CreateStream(&stream);
    if (FAILED(hr)) return hr;
    hr = stream->InitializeFromMemory(const_cast<BYTE*>(jpeg.data()), static_cast<DWORD>(jpeg.size()));
    if (FAILED(hr)) return hr;
    ComPtr<IWICBitmapDecoder> decoder;
    hr = m_factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr)) return hr;
    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr)) return hr;
    UINT sw = 0, sh = 0;
    hr = frame->GetSize(&sw, &sh);
    if (FAILED(hr) || sw < 2 || sh < 2) return FAILED(hr) ? hr : E_FAIL;
    m_srcW = sw;
    m_srcH = sh;

    // Crop to the output aspect ratio, then apply digital zoom and pan/tilt inside it.
    double outAspect = static_cast<double>(width) / height;
    double cw = sw, ch = sh;
    if (cw / ch > outAspect)
        cw = ch * outAspect;
    else
        ch = cw / outAspect;
    double z = std::clamp(s.zoom, 100, 400) / 100.0;
    cw /= z;
    ch /= z;
    double cx = sw / 2.0 + std::clamp(s.pan, -100, 100) / 100.0 * (sw - cw) / 2.0;
    double cy = sh / 2.0 - std::clamp(s.tilt, -100, 100) / 100.0 * (sh - ch) / 2.0;
    WICRect rc;
    rc.Width = std::max(2, static_cast<int>(cw + 0.5));
    rc.Height = std::max(2, static_cast<int>(ch + 0.5));
    rc.X = std::clamp(static_cast<int>(cx - rc.Width / 2.0 + 0.5), 0, static_cast<int>(sw) - rc.Width);
    rc.Y = std::clamp(static_cast<int>(cy - rc.Height / 2.0 + 0.5), 0, static_cast<int>(sh) - rc.Height);

    ComPtr<IWICBitmapSource> src = frame;
    if (rc.X != 0 || rc.Y != 0 || rc.Width != static_cast<INT>(sw) || rc.Height != static_cast<INT>(sh))
    {
        ComPtr<IWICBitmapClipper> clipper;
        hr = m_factory->CreateBitmapClipper(&clipper);
        if (FAILED(hr)) return hr;
        hr = clipper->Initialize(src.Get(), &rc);
        if (FAILED(hr)) return hr;
        src = clipper;
    }
    if (static_cast<UINT>(rc.Width) != width || static_cast<UINT>(rc.Height) != height)
    {
        ComPtr<IWICBitmapScaler> scaler;
        hr = m_factory->CreateBitmapScaler(&scaler);
        if (FAILED(hr)) return hr;
        hr = scaler->Initialize(src.Get(), width, height, WICBitmapInterpolationModeLinear);
        if (FAILED(hr)) return hr;
        src = scaler;
    }
    ComPtr<IWICFormatConverter> converter;
    hr = m_factory->CreateFormatConverter(&converter);
    if (FAILED(hr)) return hr;
    hr = converter->Initialize(src.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) return hr;

    const UINT stride = width * 4;
    m_bgra.resize(static_cast<size_t>(stride) * height);
    hr = converter->CopyPixels(nullptr, stride, static_cast<UINT>(m_bgra.size()), m_bgra.data());
    if (FAILED(hr)) return hr;

    nv12.resize(static_cast<size_t>(width) * height * 3 / 2);
    color::BgraToNv12(m_bgra.data(), static_cast<int>(stride), static_cast<int>(width), static_cast<int>(height),
        nv12.data(), static_cast<int>(width), nv12.data() + static_cast<size_t>(width) * height, static_cast<int>(width), s.adjust);
    if (bgra)
        *bgra = m_bgra;
    return S_OK;
}
