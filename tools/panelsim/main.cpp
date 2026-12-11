// Stands in for the tray app so the control panel can be worked on, tested and screenshotted without a camera.
// It publishes made-up camera settings and a test picture into the panel's shared section, the same way the tray
// app does, and prints the commands the panel sends back. Changes made in the panel are applied to the made-up data.
//
//   panelsim [--state streaming|ready|nocamera|connecting|error] [--image picture.jpg]
//
// Close the tray app first; both use the same section name.
#include <windows.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <cstdio>
#include <string>
#include <vector>
#include "common/PanelIpc.h"
#include "ptp/EosConstants.h"

using namespace panelipc;

namespace
{
    struct Sim
    {
        HANDLE lock = nullptr;
        uint8_t* view = nullptr;
        HWND window = nullptr;
        HWND panel = nullptr;
        Snapshot snapshot;
        std::vector<uint8_t> picture; // BGRA
        uint32_t width = 1280, height = 720;
        uint64_t frames = 0;
    } g;

    Header* Head() { return reinterpret_cast<Header*>(g.view); }

    void Lock() { WaitForSingleObject(g.lock, INFINITE); }
    void Unlock() { ReleaseMutex(g.lock); }

    void AddProperty(uint32_t code, const wchar_t* name, std::vector<const wchar_t*> labels, uint32_t current, bool readOnly = false)
    {
        Property p;
        p.code = code;
        p.name = name;
        p.readOnly = readOnly;
        p.value = current;
        for (uint32_t i = 0; i < labels.size(); i++)
            p.choices.push_back({ i, labels[i] });
        p.display = labels[current];
        g.snapshot.properties.push_back(std::move(p));
    }

    void MakeSettings(ipc::CameraState state)
    {
        using namespace eos::prop;
        Snapshot& s = g.snapshot;
        s.state = state;
        s.cameraName = L"Canon EOS 550D";
        s.virtualCamera = true;
        s.liveView = state == ipc::CameraState::Streaming;
        s.clientStreaming = s.liveView;
        s.fps = s.liveView ? 29.97 : 0;
        s.outputWidth = s.liveView ? g.width : 0;
        s.outputHeight = s.liveView ? g.height : 0;
        if (state == ipc::CameraState::Error)
            s.status = L"The camera stopped answering. Unplug it and plug it back in";
        for (uint32_t c = 0; c < ipc::kControlCount; c++)
            s.controls[c] = ipc::DefaultControl(static_cast<ipc::Control>(c));
        if (state != ipc::CameraState::Ready && state != ipc::CameraState::Streaming)
            return;

        AddProperty(AutoExposureMode, L"Shooting mode (dial)", { L"M" }, 0, true);
        AddProperty(Aperture, L"Aperture", { L"f/3.5", L"f/4", L"f/4.5", L"f/5", L"f/5.6", L"f/6.3", L"f/7.1", L"f/8", L"f/9",
            L"f/10", L"f/11", L"f/13", L"f/14", L"f/16", L"f/18", L"f/20", L"f/22" }, 4);
        AddProperty(ShutterSpeed, L"Shutter speed", { L"1/30", L"1/40", L"1/50", L"1/60", L"1/80", L"1/100", L"1/125",
            L"1/160", L"1/200", L"1/250", L"1/320", L"1/400", L"1/500" }, 3);
        AddProperty(ISOSpeed, L"ISO", { L"Auto", L"ISO 100", L"ISO 200", L"ISO 400", L"ISO 800", L"ISO 1600", L"ISO 3200",
            L"ISO 6400" }, 3);
        AddProperty(ExpCompensation, L"Exposure compensation", { L"-2", L"-1 2/3", L"-1 1/3", L"-1", L"-2/3", L"-1/3", L"0",
            L"+1/3", L"+2/3", L"+1", L"+1 1/3", L"+1 2/3", L"+2" }, 6);
        AddProperty(MeteringMode, L"Metering mode", { L"Evaluative", L"Partial", L"Center-weighted average" }, 0);
        AddProperty(AEB, L"Exposure bracketing (AEB)", { L"Off", L"+/-1/3", L"+/-2/3", L"+/-1", L"+/-1 1/3", L"+/-1 2/3",
            L"+/-2" }, 0);
        AddProperty(WhiteBalance, L"White balance", { L"Auto", L"Daylight", L"Shade", L"Cloudy", L"Tungsten",
            L"White fluorescent", L"Flash", L"Custom" }, 0);
        std::vector<const wchar_t*> shift = { L"-9", L"-8", L"-7", L"-6", L"-5", L"-4", L"-3", L"-2", L"-1", L"0", L"+1",
            L"+2", L"+3", L"+4", L"+5", L"+6", L"+7", L"+8", L"+9" };
        AddProperty(WhiteBalanceAdjustA, L"WB shift blue/amber", shift, 9);
        AddProperty(WhiteBalanceAdjustB, L"WB shift green/magenta", shift, 9);
        AddProperty(PictureStyle, L"Picture style", { L"Standard", L"Portrait", L"Landscape", L"Neutral", L"Faithful",
            L"Monochrome", L"User defined 1", L"User defined 2", L"User defined 3" }, 0);
        AddProperty(AloMode, L"Auto Lighting Optimizer", { L"Standard", L"Low", L"Strong", L"Off" }, 0);
        AddProperty(ColorSpace, L"Color space", { L"sRGB", L"Adobe RGB" }, 0);
        AddProperty(FocusMode, L"AF mode", { L"One Shot" }, 0, true);
        AddProperty(LvAfSystem, L"Live view AF method", { L"Quick mode", L"Live mode", L"Face detection live mode" }, 1);
        AddProperty(DriveMode, L"Drive mode", { L"Single", L"Continuous", L"Self-timer 10 s", L"Self-timer 2 s" }, 0);
        AddProperty(QuickReviewTime, L"Image review time", { L"Off", L"2 s", L"4 s", L"8 s", L"Hold" }, 1);
        AddProperty(LensName, L"Lens", { L"EF-S18-55mm f/3.5-5.6 IS" }, 0, true);
        AddProperty(BatteryPower, L"Battery", { L"Full" }, 0, true);
        AddProperty(AvailableShots, L"Shots remaining", { L"1462" }, 0, true);
        AddProperty(ShutterCounter, L"Shutter count", { L"12408" }, 0, true);
        AddProperty(CaptureDestination, L"Save photos to", { L"Computer" }, 0, true);
    }

    void PublishSnapshot()
    {
        std::vector<uint8_t> bytes = Serialize(g.snapshot);
        Lock();
        memcpy(g.view + kSnapshotOffset, bytes.data(), bytes.size());
        Head()->snapshotBytes = static_cast<uint32_t>(bytes.size());
        Head()->snapshotSeq++;
        Unlock();
    }

    // SMPTE-style colour bars over a grey ramp, with a strip that moves so you can see the preview is live.
    void MakeTestPicture()
    {
        g.picture.assign(static_cast<size_t>(g.width) * g.height * 4, 0);
        const uint8_t bars[7][3] = { { 191, 191, 191 }, { 0, 191, 191 }, { 191, 191, 0 }, { 0, 191, 0 },
            { 191, 0, 191 }, { 0, 0, 191 }, { 191, 0, 0 } }; // BGR: grey, yellow, cyan, green, magenta, red, blue
        for (uint32_t y = 0; y < g.height; y++)
            for (uint32_t x = 0; x < g.width; x++)
            {
                uint8_t* p = &g.picture[(static_cast<size_t>(y) * g.width + x) * 4];
                if (y < g.height * 2 / 3)
                {
                    const uint8_t* c = bars[x * 7 / g.width];
                    p[0] = c[0], p[1] = c[1], p[2] = c[2];
                }
                else
                {
                    uint8_t v = static_cast<uint8_t>(x * 255 / (g.width - 1));
                    p[0] = p[1] = p[2] = v;
                }
                p[3] = 255;
            }
    }

    bool LoadPicture(const wchar_t* path)
    {
        IWICImagingFactory* factory = nullptr;
        IWICBitmapDecoder* decoder = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICBitmapScaler* scaler = nullptr;
        IWICFormatConverter* converter = nullptr;
        bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
            && SUCCEEDED(factory->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))
            && SUCCEEDED(decoder->GetFrame(0, &frame))
            && SUCCEEDED(factory->CreateBitmapScaler(&scaler))
            && SUCCEEDED(scaler->Initialize(frame, g.width, g.height, WICBitmapInterpolationModeFant))
            && SUCCEEDED(factory->CreateFormatConverter(&converter))
            && SUCCEEDED(converter->Initialize(scaler, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                WICBitmapPaletteTypeCustom));
        if (ok)
        {
            g.picture.resize(static_cast<size_t>(g.width) * g.height * 4);
            ok = SUCCEEDED(converter->CopyPixels(nullptr, g.width * 4, static_cast<UINT>(g.picture.size()), g.picture.data()));
        }
        for (IUnknown* u : std::initializer_list<IUnknown*>{ converter, scaler, frame, decoder, factory })
            if (u)
                u->Release();
        return ok;
    }

    void PublishPreview()
    {
        Lock();
        uint8_t* out = g.view + kPreviewOffset;
        memcpy(out, g.picture.data(), g.picture.size());
        // A white strip sweeping along the bottom edge.
        uint32_t x0 = static_cast<uint32_t>((g.frames * 8) % g.width);
        for (uint32_t y = g.height - 6; y < g.height; y++)
            for (uint32_t x = x0; x < std::min(x0 + 120, g.width); x++)
                memset(out + (static_cast<size_t>(y) * g.width + x) * 4, 255, 4);
        Head()->previewWidth = g.width;
        Head()->previewHeight = g.height;
        Head()->previewSeq++;
        Unlock();
        g.frames++;
    }

    const wchar_t* CommandName(Command c)
    {
        switch (c)
        {
        case Command::Hello: return L"Hello";
        case Command::Bye: return L"Bye";
        case Command::AutoFocus: return L"AutoFocus";
        case Command::FocusStep: return L"FocusStep";
        case Command::TakePhoto: return L"TakePhoto";
        case Command::PopupFlash: return L"PopupFlash";
        case Command::Magnify: return L"Magnify";
        case Command::SetProperty: return L"SetProperty";
        case Command::SetControl: return L"SetControl";
        case Command::ResetImage: return L"ResetImage";
        default: return L"?";
        }
    }

    void Handle(const CommandData& c)
    {
        auto command = static_cast<Command>(c.command);
        wprintf(L"%-12ls a=%lld b=%lld c=%lld\n", CommandName(command), c.a, c.b, c.c);
        fflush(stdout);
        switch (command)
        {
        case Command::Hello:
            g.panel = reinterpret_cast<HWND>(static_cast<intptr_t>(c.a));
            Lock();
            Head()->panelWindow = static_cast<uint64_t>(c.a);
            Unlock();
            PublishSnapshot();
            break;
        case Command::Bye:
            g.panel = nullptr;
            Lock();
            Head()->panelWindow = 0;
            Unlock();
            break;
        case Command::SetProperty:
            for (Property& p : g.snapshot.properties)
                if (p.code == static_cast<uint32_t>(c.a) && c.b >= 0 && c.b < static_cast<int64_t>(p.choices.size()))
                {
                    p.value = static_cast<uint32_t>(c.b);
                    p.display = p.choices[p.value].label;
                }
            PublishSnapshot();
            break;
        case Command::SetControl:
            if (c.a >= 0 && c.a < static_cast<int64_t>(ipc::kControlCount))
                g.snapshot.controls[c.a].value = static_cast<LONG>(c.b);
            PublishSnapshot();
            break;
        case Command::ResetImage:
            for (ipc::Control ctl : { ipc::Control::Zoom, ipc::Control::Pan, ipc::Control::Tilt, ipc::Control::Brightness,
                     ipc::Control::Contrast, ipc::Control::Saturation })
                g.snapshot.controls[static_cast<size_t>(ctl)].value = ipc::DefaultControl(ctl).def;
            PublishSnapshot();
            break;
        default:
            break;
        }
    }

    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (msg == WM_COPYDATA)
        {
            auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
            if (cds->dwData != kCopyDataTag || cds->cbData != sizeof(CommandData))
                return FALSE;
            CommandData c;
            memcpy(&c, cds->lpData, sizeof(c));
            Handle(c);
            return TRUE;
        }
        if (msg == WM_TIMER)
        {
            if (g.panel && g.snapshot.state == ipc::CameraState::Streaming)
                PublishPreview();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

int wmain(int argc, wchar_t** argv)
{
    ipc::CameraState state = ipc::CameraState::Streaming;
    const wchar_t* image = nullptr;
    for (int i = 1; i < argc; i++)
    {
        std::wstring a = argv[i];
        if (a == L"--state" && i + 1 < argc)
        {
            std::wstring s = argv[++i];
            state = s == L"ready" ? ipc::CameraState::Ready
                : s == L"nocamera" ? ipc::CameraState::NoCamera
                : s == L"connecting" ? ipc::CameraState::Connecting
                : s == L"error" ? ipc::CameraState::Error
                : ipc::CameraState::Streaming;
        }
        else if (a == L"--image" && i + 1 < argc)
            image = argv[++i];
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (!image || !LoadPicture(image))
    {
        if (image)
            fwprintf(stderr, L"Can't read %ls, using colour bars\n", image);
        MakeTestPicture();
    }
    MakeSettings(state);

    g.lock = CreateMutexW(nullptr, FALSE, kLockName);
    HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, static_cast<DWORD>(kSectionBytes >> 32),
        static_cast<DWORD>(kSectionBytes), kSectionName);
    if (!g.lock || !section || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        fwprintf(stderr, L"The panel section already exists. Is the tray app running?\n");
        return 1;
    }
    g.view = static_cast<uint8_t*>(MapViewOfFile(section, FILE_MAP_ALL_ACCESS, 0, 0, kSectionBytes));

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"CanonOldEosCamera.PanelSim";
    RegisterClassW(&wc);
    g.window = CreateWindowW(wc.lpszClassName, L"panelsim", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    SetTimer(g.window, 1, 33, nullptr);

    Lock();
    Header* h = Head();
    h->magic = kMagic;
    h->version = kVersion;
    h->trayPid = GetCurrentProcessId();
    h->trayWindow = reinterpret_cast<uint64_t>(g.window);
    Unlock();
    PublishSnapshot();
    wprintf(L"Publishing. Open the panel now; Ctrl+C to stop.\n");
    fflush(stdout);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        DispatchMessageW(&msg);
    return 0;
}
