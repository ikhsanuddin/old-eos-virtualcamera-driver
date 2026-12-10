// The first test against the camera: talks Canon EOS PTP to the 550D through WPD,
// lists its properties, runs live view and measures the frame rate.
// Usage: ptptest [--frames N] [--out DIR] [--af] [--set CODE=VALUE] [--focus N]
#include "../../src/ptp/EosCamera.h"
#include "../../src/ptp/EosValues.h"

#include <objbase.h>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>

using namespace eos;

static bool JpegSize(const std::vector<uint8_t>& j, int& w, int& h)
{
    for (size_t i = 2; i + 9 < j.size();)
    {
        if (j[i] != 0xFF) { i++; continue; }
        uint8_t m = j[i + 1];
        if (m == 0xC0 || m == 0xC1 || m == 0xC2)
        {
            h = (j[i + 5] << 8) | j[i + 6];
            w = (j[i + 7] << 8) | j[i + 8];
            return true;
        }
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { i += 2; continue; }
        i += 2 + ((j[i + 2] << 8) | j[i + 3]);
    }
    return false;
}

static void SaveFile(const std::wstring& path, const std::vector<uint8_t>& data)
{
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

int wmain(int argc, wchar_t** argv)
{
    int frames = 90;
    std::wstring outDir = L".";
    bool doAf = false;
    int focusSteps = 0;
    std::vector<std::pair<uint32_t, uint32_t>> sets;
    for (int i = 1; i < argc; i++)
    {
        std::wstring a = argv[i];
        if (a == L"--frames" && i + 1 < argc) frames = _wtoi(argv[++i]);
        else if (a == L"--out" && i + 1 < argc) outDir = argv[++i];
        else if (a == L"--af") doAf = true;
        else if (a == L"--focus" && i + 1 < argc) focusSteps = _wtoi(argv[++i]);
        else if (a == L"--set" && i + 1 < argc)
        {
            std::wstring kv = argv[++i];
            size_t eq = kv.find(L'=');
            if (eq != std::wstring::npos)
                sets.emplace_back(wcstoul(kv.substr(0, eq).c_str(), nullptr, 16), wcstoul(kv.substr(eq + 1).c_str(), nullptr, 0));
        }
    }

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) { wprintf(L"CoInitializeEx failed 0x%08X\n", hr); return 1; }

    std::vector<WpdDeviceInfo> devices;
    hr = WpdTransport::Enumerate(devices);
    wprintf(L"Enumerate: 0x%08X, %zu Canon device(s)\n", hr, devices.size());
    for (const auto& d : devices)
        wprintf(L"  %s | %s | %s\n", d.friendlyName.c_str(), d.manufacturer.c_str(), d.id.c_str());
    if (devices.empty()) { wprintf(L"No Canon camera found. Is it on and connected?\n"); return 2; }

    EosCamera cam;
    auto t0 = std::chrono::steady_clock::now();
    hr = cam.Connect(devices[0].id, devices[0].friendlyName);
    auto connectMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    wprintf(L"Connect: 0x%08X (PTP 0x%04X) in %lld ms\n", hr, cam.LastResponseCode(), connectMs);
    if (FAILED(hr)) return 3;

    wprintf(L"Ops: RemoteReleaseOn=%d KeepDeviceOn=%d InitiateViewfinder=%d DoAf=%d DriveLens=%d Zoom=%d PopupFlash=%d\n",
        cam.SupportsOperation(op::RemoteReleaseOn), cam.SupportsOperation(op::KeepDeviceOn), cam.SupportsOperation(op::InitiateViewfinder),
        cam.SupportsOperation(op::DoAf), cam.SupportsOperation(op::DriveLens), cam.SupportsOperation(op::Zoom), cam.SupportsOperation(op::PopupBuiltinFlash));

    for (auto [code, value] : sets)
    {
        HRESULT shr = cam.SetProperty(code, value);
        wprintf(L"Set %04X = 0x%X: 0x%08X (PTP 0x%04X)\n", code, value, shr, cam.LastResponseCode());
        cam.PollEvents();
    }

    auto props = cam.Properties();
    wprintf(L"\n%zu properties:\n", props.size());
    for (const auto& p : props)
    {
        const wchar_t* name = PropertyName(p.code);
        wprintf(L"  %04X %-28s %-22s %s allowed=%zu\n", p.code, name ? name : L"", FormatProperty(p).c_str(),
            p.readOnly ? L"(ro)" : L"    ", p.allowed.size());
        if (name && !p.allowed.empty() && p.allowed.size() <= 64)
        {
            std::wstring list;
            for (uint32_t v : p.allowed) { list += FormatValue(p.code, v); list += L", "; }
            wprintf(L"       -> %s\n", list.c_str());
        }
    }

    t0 = std::chrono::steady_clock::now();
    hr = cam.StartLiveView();
    wprintf(L"\nStartLiveView: 0x%08X (PTP 0x%04X)\n", hr, cam.LastResponseCode());
    if (FAILED(hr)) { cam.Disconnect(); return 4; }

    int got = 0, notReady = 0, errors = 0;
    size_t bytes = 0;
    std::chrono::steady_clock::time_point firstFrame{};
    LiveViewFrame frame, last;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (got < frames && std::chrono::steady_clock::now() < deadline)
    {
        HRESULT fhr = cam.GetLiveViewFrame(frame);
        if (fhr == S_OK)
        {
            if (got == 0)
            {
                firstFrame = std::chrono::steady_clock::now();
                auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(firstFrame - t0).count();
                int w = 0, h = 0;
                JpegSize(frame.jpeg, w, h);
                wprintf(L"First frame after %lld ms: %zu bytes, %dx%d, AF frame %s\n", ms, frame.jpeg.size(), w, h, frame.hasAfFrame ? L"yes" : L"no");
                SaveFile(outDir + L"\\lv_first.jpg", frame.jpeg);
                if (doAf)
                {
                    HRESULT ahr = cam.AutoFocus();
                    wprintf(L"AutoFocus: 0x%08X (PTP 0x%04X)\n", ahr, cam.LastResponseCode());
                }
                if (focusSteps)
                {
                    HRESULT dhr = cam.DriveLens(focusSteps);
                    wprintf(L"DriveLens(%d): 0x%08X (PTP 0x%04X)\n", focusSteps, dhr, cam.LastResponseCode());
                }
            }
            got++;
            bytes += frame.jpeg.size();
            last = frame;
        }
        else if (fhr == S_FALSE)
        {
            notReady++;
            Sleep(5);
        }
        else
        {
            errors++;
            wprintf(L"Frame error 0x%08X (PTP 0x%04X)\n", fhr, cam.LastResponseCode());
            if (errors > 5) break;
            Sleep(50);
        }
        if (got > 0 && got % 30 == 0)
            cam.PollEvents();
    }
    if (got > 1)
    {
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - firstFrame).count();
        wprintf(L"Frames: %d in %.2f s = %.1f fps, avg %zu KB, not-ready %d, errors %d\n", got, secs, (got - 1) / secs, bytes / got / 1024, notReady, errors);
        SaveFile(outDir + L"\\lv_last.jpg", last.jpeg);
    }
    else
    {
        wprintf(L"Frames: %d, not-ready %d, errors %d\n", got, notReady, errors);
    }

    hr = cam.StopLiveView();
    wprintf(L"StopLiveView: 0x%08X (PTP 0x%04X)\n", hr, cam.LastResponseCode());
    cam.Disconnect();
    wprintf(L"Disconnected.\n");
    CoUninitialize();
    return got > 0 ? 0 : 5;
}
