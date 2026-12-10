// Client-side test of the virtual camera: opens it like any webcam app, reads frames,
// saves one as BMP and exercises the Windows camera controls.
// Usage: vcamtest [--name EOS] [--frames 90] [--out DIR] [--width 1280 --height 720] [--controls] [--set-brightness N] [--set-iris F*10]
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <strmif.h>
#include <uuids.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <mfvirtualcamera.h>
#include <wrl/client.h>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>
#include "../../src/common/ColorConvert.h"

using Microsoft::WRL::ComPtr;

static void SaveBmp(const std::wstring& path, const std::vector<uint8_t>& bgra, int w, int h)
{
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    ih.biSize = sizeof(ih);
    ih.biWidth = w;
    ih.biHeight = -h;
    ih.biPlanes = 1;
    ih.biBitCount = 32;
    ih.biCompression = BI_RGB;
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + static_cast<DWORD>(bgra.size());
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") || !f)
        return;
    fwrite(&fh, sizeof(fh), 1, f);
    fwrite(&ih, sizeof(ih), 1, f);
    fwrite(bgra.data(), 1, bgra.size(), f);
    fclose(f);
}

static const wchar_t* SubtypeName(const GUID& g)
{
    if (g == MFVideoFormat_NV12) return L"NV12";
    if (g == MFVideoFormat_YUY2) return L"YUY2";
    if (g == MFVideoFormat_RGB32) return L"RGB32";
    if (g == MFVideoFormat_MJPG) return L"MJPG";
    return L"other";
}

static void DumpAm(IAMCameraControl* cc, IAMVideoProcAmp* pa);

static void DumpKs(IMFMediaSource* source)
{
    ComPtr<IKsControl> ks;
    HRESULT hr = source->QueryInterface(IID_PPV_ARGS(&ks));
    wprintf(L"IKsControl on MF source: 0x%08X\n", hr);
    if (!ks)
        return;
    struct { GUID set; ULONG id; const wchar_t* name; } props[] = {
        { PROPSETID_VIDCAP_VIDEOPROCAMP, KSPROPERTY_VIDEOPROCAMP_BRIGHTNESS, L"Brightness" },
        { PROPSETID_VIDCAP_VIDEOPROCAMP, KSPROPERTY_VIDEOPROCAMP_GAIN, L"Gain(ISO)" },
        { PROPSETID_VIDCAP_VIDEOPROCAMP, KSPROPERTY_VIDEOPROCAMP_WHITEBALANCE, L"WhiteBalance" },
        { PROPSETID_VIDCAP_CAMERACONTROL, KSPROPERTY_CAMERACONTROL_ZOOM, L"Zoom" },
        { PROPSETID_VIDCAP_CAMERACONTROL, KSPROPERTY_CAMERACONTROL_FOCUS, L"Focus" },
        { PROPSETID_VIDCAP_CAMERACONTROL, KSPROPERTY_CAMERACONTROL_IRIS, L"Iris" },
        { PROPSETID_VIDCAP_CAMERACONTROL, KSPROPERTY_CAMERACONTROL_EXPOSURE, L"Exposure" },
    };
    for (auto& p : props)
    {
        KSPROPERTY_VIDEOPROCAMP_S s{};
        s.Property.Set = p.set;
        s.Property.Id = p.id;
        s.Property.Flags = KSPROPERTY_TYPE_GET;
        ULONG ret = 0;
        HRESULT g = ks->KsProperty(&s.Property, sizeof(s), &s, sizeof(s), &ret);
        struct { KSPROPERTY_DESCRIPTION d; KSPROPERTY_MEMBERSHEADER h; KSPROPERTY_STEPPING_LONG st; } range{};
        KSPROPERTY q{};
        q.Set = p.set;
        q.Id = p.id;
        q.Flags = KSPROPERTY_TYPE_BASICSUPPORT;
        HRESULT b = ks->KsProperty(&q, sizeof(q), &range, sizeof(range), &ret);
        wprintf(L"  KS %-12s get 0x%08X value %ld flags %lu caps %lu | range 0x%08X [%ld..%ld step %lu]\n", p.name, g, s.Value, s.Flags,
            s.Capabilities, b, range.st.Bounds.SignedMinimum, range.st.Bounds.SignedMaximum, range.st.SteppingDelta);
    }
}

static void DumpDirectShow(const std::wstring& name)
{
    ComPtr<ICreateDevEnum> devEnum;
    HRESULT hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&devEnum));
    ComPtr<IEnumMoniker> monikers;
    if (FAILED(hr) || devEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &monikers, 0) != S_OK)
    {
        wprintf(L"DirectShow: no video input devices (0x%08X)\n", hr);
        return;
    }
    ComPtr<IMoniker> m;
    while (monikers->Next(1, &m, nullptr) == S_OK)
    {
        ComPtr<IPropertyBag> bag;
        VARIANT v;
        VariantInit(&v);
        std::wstring fn;
        if (SUCCEEDED(m->BindToStorage(nullptr, nullptr, IID_PPV_ARGS(&bag))) && SUCCEEDED(bag->Read(L"FriendlyName", &v, nullptr)))
            fn = v.bstrVal;
        VariantClear(&v);
        wprintf(L"DirectShow device: %s\n", fn.c_str());
        if (fn.find(name) != std::wstring::npos)
        {
            ComPtr<IBaseFilter> filter;
            hr = m->BindToObject(nullptr, nullptr, IID_PPV_ARGS(&filter));
            wprintf(L"  BindToObject: 0x%08X\n", hr);
            if (filter)
            {
                ComPtr<IAMCameraControl> cc;
                ComPtr<IAMVideoProcAmp> pa;
                filter.As(&cc);
                filter.As(&pa);
                wprintf(L"  IAMCameraControl %ls, IAMVideoProcAmp %ls\n", cc ? L"yes" : L"no", pa ? L"yes" : L"no");
                CLSID clsid{};
                filter->GetClassID(&clsid);
                wchar_t cls[64];
                StringFromGUID2(clsid, cls, 64);
                ComPtr<IUnknown> probe;
                wprintf(L"  filter CLSID %s IKsControl %ls IKsPropertySet %ls ISpecifyPropertyPages %ls\n", cls,
                    SUCCEEDED(filter->QueryInterface(__uuidof(IKsControl), reinterpret_cast<void**>(probe.ReleaseAndGetAddressOf()))) ? L"yes" : L"no",
                    SUCCEEDED(filter->QueryInterface(IID_IKsPropertySet, reinterpret_cast<void**>(probe.ReleaseAndGetAddressOf()))) ? L"yes" : L"no",
                    SUCCEEDED(filter->QueryInterface(IID_ISpecifyPropertyPages, reinterpret_cast<void**>(probe.ReleaseAndGetAddressOf()))) ? L"yes" : L"no");
                ComPtr<IEnumPins> pins;
                ComPtr<IPin> pin;
                if (SUCCEEDED(filter->EnumPins(&pins)))
                    while (pins->Next(1, &pin, nullptr) == S_OK)
                    {
                        ComPtr<IUnknown> q;
                        wprintf(L"  pin: IKsPropertySet %ls IAMStreamConfig %ls IKsControl %ls\n",
                            SUCCEEDED(pin->QueryInterface(IID_IKsPropertySet, reinterpret_cast<void**>(q.ReleaseAndGetAddressOf()))) ? L"yes" : L"no",
                            SUCCEEDED(pin->QueryInterface(IID_IAMStreamConfig, reinterpret_cast<void**>(q.ReleaseAndGetAddressOf()))) ? L"yes" : L"no",
                            SUCCEEDED(pin->QueryInterface(__uuidof(IKsControl), reinterpret_cast<void**>(q.ReleaseAndGetAddressOf()))) ? L"yes" : L"no");
                        pin.Reset();
                    }
                DumpAm(cc.Get(), pa.Get());
            }
        }
        m.Reset();
    }
}

static void DumpControls(IMFMediaSource* source)
{
    ComPtr<IAMCameraControl> cc;
    ComPtr<IAMVideoProcAmp> pa;
    HRESULT hr1 = source->QueryInterface(IID_PPV_ARGS(&cc));
    HRESULT hr2 = source->QueryInterface(IID_PPV_ARGS(&pa));
    wprintf(L"IAMCameraControl: 0x%08X, IAMVideoProcAmp: 0x%08X\n", hr1, hr2);
    DumpAm(cc.Get(), pa.Get());
    DumpKs(source);
}

static void DumpAm(IAMCameraControl* cc, IAMVideoProcAmp* pa)
{
    struct { long id; const wchar_t* name; } camProps[] = {
        { CameraControl_Pan, L"Pan" }, { CameraControl_Tilt, L"Tilt" }, { CameraControl_Zoom, L"Zoom" },
        { CameraControl_Exposure, L"Exposure" }, { CameraControl_Iris, L"Iris" }, { CameraControl_Focus, L"Focus" },
    };
    struct { long id; const wchar_t* name; } ampProps[] = {
        { VideoProcAmp_Brightness, L"Brightness" }, { VideoProcAmp_Contrast, L"Contrast" }, { VideoProcAmp_Saturation, L"Saturation" },
        { VideoProcAmp_WhiteBalance, L"WhiteBalance" }, { VideoProcAmp_Gain, L"Gain" }, { VideoProcAmp_BacklightCompensation, L"Backlight" },
        { VideoProcAmp_Hue, L"Hue" },
    };
    if (cc)
        for (auto& p : camProps)
        {
            long mn = 0, mx = 0, step = 0, def = 0, caps = 0, val = 0, flags = 0;
            HRESULT r = cc->GetRange(p.id, &mn, &mx, &step, &def, &caps);
            HRESULT g = cc->Get(p.id, &val, &flags);
            wprintf(L"  %-13s range 0x%08X [%ld..%ld step %ld def %ld caps %ld]  get 0x%08X value %ld flags %ld\n", p.name, r, mn, mx, step, def, caps, g, val, flags);
        }
    if (pa)
        for (auto& p : ampProps)
        {
            long mn = 0, mx = 0, step = 0, def = 0, caps = 0, val = 0, flags = 0;
            HRESULT r = pa->GetRange(p.id, &mn, &mx, &step, &def, &caps);
            HRESULT g = pa->Get(p.id, &val, &flags);
            wprintf(L"  %-13s range 0x%08X [%ld..%ld step %ld def %ld caps %ld]  get 0x%08X value %ld flags %ld\n", p.name, r, mn, mx, step, def, caps, g, val, flags);
        }
}

int wmain(int argc, wchar_t** argv)
{
    std::wstring name = L"EOS";
    std::wstring outDir = L".";
    int frames = 90;
    UINT32 wantW = 1280, wantH = 720;
    bool controls = false;
    bool setBrightness = false;
    long brightness = 0;
    bool setIris = false;
    long iris = 0;
    std::wstring createName;
    for (int i = 1; i < argc; i++)
    {
        std::wstring a = argv[i];
        if (a == L"--name" && i + 1 < argc) name = argv[++i];
        else if (a == L"--frames" && i + 1 < argc) frames = _wtoi(argv[++i]);
        else if (a == L"--out" && i + 1 < argc) outDir = argv[++i];
        else if (a == L"--width" && i + 1 < argc) wantW = static_cast<UINT32>(_wtoi(argv[++i]));
        else if (a == L"--height" && i + 1 < argc) wantH = static_cast<UINT32>(_wtoi(argv[++i]));
        else if (a == L"--controls") controls = true;
        else if (a == L"--set-brightness" && i + 1 < argc) { setBrightness = true; brightness = _wtol(argv[++i]); }
        else if (a == L"--set-iris" && i + 1 < argc) { setIris = true; iris = _wtol(argv[++i]); }
        else if (a == L"--create" && i + 1 < argc) createName = argv[++i];
    }

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);

    if (!createName.empty())
    {
        // Diagnostic: register a session virtual camera backed by our media source, then remove it.
        IMFVirtualCamera* cam = nullptr;
        HRESULT hr = MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_Session,
            MFVirtualCameraAccess_CurrentUser, createName.c_str(), L"{316485B9-EB6B-461C-A377-E4FF2971FB70}", nullptr, 0, &cam);
        wprintf(L"MFCreateVirtualCamera('%ls'): 0x%08X\n", createName.c_str(), hr);
        if (SUCCEEDED(hr))
        {
            hr = cam->Start(nullptr);
            wprintf(L"Start: 0x%08X\n", hr);
            Sleep(3000);
            wprintf(L"Remove: 0x%08X\n", cam->Remove());
            cam->Shutdown();
            cam->Release();
        }
        MFShutdown();
        return SUCCEEDED(hr) ? 0 : 1;
    }

    ComPtr<IMFAttributes> attrs;
    MFCreateAttributes(&attrs, 1);
    attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    HRESULT hr = MFEnumDeviceSources(attrs.Get(), &devices, &count);
    wprintf(L"Video capture devices: %u (0x%08X)\n", count, hr);
    int pick = -1;
    for (UINT32 i = 0; i < count; i++)
    {
        WCHAR* fn = nullptr;
        UINT32 len = 0;
        devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &fn, &len);
        wprintf(L"  [%u] %s\n", i, fn ? fn : L"?");
        if (pick < 0 && fn && wcsstr(fn, name.c_str()))
            pick = static_cast<int>(i);
        CoTaskMemFree(fn);
    }
    if (pick < 0)
    {
        wprintf(L"No device matching '%s'\n", name.c_str());
        return 2;
    }

    ComPtr<IMFMediaSource> source;
    auto t0 = std::chrono::steady_clock::now();
    hr = devices[pick]->ActivateObject(IID_PPV_ARGS(&source));
    wprintf(L"Activate: 0x%08X\n", hr);
    for (UINT32 i = 0; i < count; i++)
        devices[i]->Release();
    CoTaskMemFree(devices);
    if (FAILED(hr))
        return 3;

    if (controls || setBrightness)
    {
        DumpControls(source.Get());
        DumpDirectShow(name);
    }
    if (setBrightness)
    {
        ComPtr<IAMVideoProcAmp> pa;
        if (SUCCEEDED(source.As(&pa)))
        {
            hr = pa->Set(VideoProcAmp_Brightness, brightness, VideoProcAmp_Flags_Manual);
            long v = 0, f = 0;
            pa->Get(VideoProcAmp_Brightness, &v, &f);
            wprintf(L"Set brightness %ld: 0x%08X, now %ld\n", brightness, hr, v);
        }
    }

    if (setIris)
    {
        // Aperture through the standard camera-control interface (what Zoom/OBS/Skype property pages use).
        ComPtr<IAMCameraControl> cc;
        if (SUCCEEDED(source.As(&cc)))
        {
            long mn = 0, mx = 0, step = 0, def = 0, caps = 0, v = 0, f = 0;
            HRESULT r = cc->GetRange(CameraControl_Iris, &mn, &mx, &step, &def, &caps);
            cc->Get(CameraControl_Iris, &v, &f);
            wprintf(L"Iris range 0x%08X: %ld..%ld step %ld default %ld caps %ld; current %ld (f/%.1f)\n", r, mn, mx, step, def, caps, v, v / 10.0);
            hr = cc->Set(CameraControl_Iris, iris, CameraControl_Flags_Manual);
            wprintf(L"Set iris %ld (f/%.1f): 0x%08X\n", iris, iris / 10.0, hr);
            for (int i = 0; i < 4; i++)
            {
                Sleep(700);
                cc->Get(CameraControl_Iris, &v, &f);
                wprintf(L"  read back after %d ms: %ld (f/%.1f) flags %ld\n", (i + 1) * 700, v, v / 10.0, f);
            }
        }
        else
            wprintf(L"IAMCameraControl not available\n");
    }

    ComPtr<IMFSourceReader> reader;
    hr = MFCreateSourceReaderFromMediaSource(source.Get(), nullptr, &reader);
    wprintf(L"SourceReader: 0x%08X\n", hr);
    if (FAILED(hr))
        return 4;

    DWORD chosen = MAXDWORD;
    for (DWORD i = 0;; i++)
    {
        ComPtr<IMFMediaType> t;
        if (FAILED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, i, &t)))
            break;
        GUID sub{};
        UINT32 w = 0, h = 0, n = 0, d = 0;
        t->GetGUID(MF_MT_SUBTYPE, &sub);
        MFGetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, &w, &h);
        MFGetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, &n, &d);
        wprintf(L"  type %u: %s %ux%u %u/%u\n", i, SubtypeName(sub), w, h, n, d);
        if (chosen == MAXDWORD && sub == MFVideoFormat_NV12 && w == wantW && h == wantH)
        {
            chosen = i;
            reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, t.Get());
        }
    }
    wprintf(L"Using NV12 %ux%u (type %d)\n", wantW, wantH, chosen == MAXDWORD ? -1 : static_cast<int>(chosen));

    int got = 0, gaps = 0;
    LONGLONG firstTs = -1, lastTs = 0;
    std::chrono::steady_clock::time_point firstAt{};
    std::vector<uint8_t> lastFrame;
    std::vector<uint8_t> firstFrame;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (got < frames && std::chrono::steady_clock::now() < deadline)
    {
        DWORD stream = 0, flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &stream, &flags, &ts, &sample);
        if (FAILED(hr))
        {
            wprintf(L"ReadSample failed 0x%08X\n", hr);
            break;
        }
        if (!sample)
        {
            gaps++;
            continue;
        }
        if (got == 0)
        {
            firstAt = std::chrono::steady_clock::now();
            wprintf(L"First sample after %lld ms\n", std::chrono::duration_cast<std::chrono::milliseconds>(firstAt - t0).count());
        }
        if (firstTs < 0)
            firstTs = ts;
        lastTs = ts;
        ComPtr<IMFMediaBuffer> buf;
        sample->ConvertToContiguousBuffer(&buf);
        BYTE* data = nullptr;
        DWORD len = 0;
        if (buf && SUCCEEDED(buf->Lock(&data, nullptr, &len)))
        {
            lastFrame.assign(data, data + len);
            if (got == 0)
                firstFrame = lastFrame;
            buf->Unlock();
        }
        got++;
    }
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - firstAt).count();
    wprintf(L"Samples: %d in %.2f s = %.1f fps (timestamps span %.2f s), empty %d\n", got, secs, got > 1 ? (got - 1) / secs : 0.0,
        (lastTs - firstTs) / 1e7, gaps);

    auto save = [&](const std::vector<uint8_t>& nv12, const wchar_t* file) {
        if (nv12.size() < static_cast<size_t>(wantW) * wantH * 3 / 2)
            return;
        std::vector<uint8_t> bgra(static_cast<size_t>(wantW) * wantH * 4);
        color::Nv12ToBgra(nv12.data(), static_cast<int>(wantW), nv12.data() + static_cast<size_t>(wantW) * wantH, static_cast<int>(wantW),
            static_cast<int>(wantW), static_cast<int>(wantH), bgra.data(), static_cast<long>(wantW * 4), static_cast<int>(wantW), static_cast<int>(wantH));
        SaveBmp(outDir + L"\\" + file, bgra, static_cast<int>(wantW), static_cast<int>(wantH));
    };
    save(firstFrame, L"vcam_first.bmp");
    save(lastFrame, L"vcam_last.bmp");

    reader.Reset();
    source->Shutdown();
    MFShutdown();
    CoUninitialize();
    return got > 0 ? 0 : 5;
}
