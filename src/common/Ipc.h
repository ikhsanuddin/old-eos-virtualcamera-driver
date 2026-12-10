// Shared-memory contract between the tray app (camera owner, frame producer) and the
// virtual-camera media source (runs inside Frame Server as LocalService, frame consumer).
//
// The media source creates the section and events in the Global namespace (LocalService has
// SeCreateGlobalPrivilege; a non-elevated user process does not) with a DACL that lets the
// interactive user write and a Low mandatory label so a medium-integrity app can open it.
// The app polls OpenFileMapping until the section exists.
#pragma once

#include <windows.h>
#include <cstdint>

namespace ipc
{
    constexpr wchar_t kSectionName[] = L"Global\\CanonOldEosCamera.Shared.v3";
    constexpr wchar_t kFrameEventName[] = L"Global\\CanonOldEosCamera.Frame.v3";     // app -> source: new frame
    constexpr wchar_t kCommandEventName[] = L"Global\\CanonOldEosCamera.Command.v3"; // source -> app: new command / stream state
    // SYSTEM, LocalService, Administrators, Interactive users, write-restricted service tokens: full access.
    // Low integrity label with no-write-up, so a medium-integrity app can write.
    constexpr wchar_t kSddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;LS)(A;;GA;;;BA)(A;;GA;;;IU)(A;;GA;;;WR)S:(ML;;NW;;;LW)";

    constexpr uint32_t kMagic = 0x44353543; // 'C55D'
    constexpr uint32_t kVersion = 3;

    constexpr uint32_t kMaxWidth = 1920;
    constexpr uint32_t kMaxHeight = 1080;
    constexpr uint32_t kMaxFrameBytes = kMaxWidth * kMaxHeight * 3 / 2; // NV12
    constexpr uint32_t kSlots = 3;
    constexpr uint32_t kCommandSlots = 64;
    constexpr uint32_t kMaxPhotoBytes = 24u * 1024 * 1024; // one full-size JPEG from the camera
    constexpr uint32_t kPhotoWidth = 5184;                 // advertised photo size (550D "L"); the JPEG delivered can be smaller (live view fallback, other bodies)
    constexpr uint32_t kPhotoHeight = 3456;

    enum class CameraState : LONG
    {
        NoApp = 0,        // app not attached
        NoCamera = 1,     // app running, camera not plugged in
        Connecting = 2,
        Ready = 3,        // connected, live view off
        Streaming = 4,    // live view running, frames flowing
        Error = 5,
    };

    // Controls exposed through IKsControl (and the app's panel).
    enum class Control : uint32_t
    {
        Zoom,           // digital zoom, percent 100..400
        Pan,            // digital pan when zoomed, -100..100
        Tilt,           // digital tilt when zoomed, -100..100
        Exposure,       // shutter speed, log2(seconds) (KS convention)
        Iris,           // aperture, f-number * 10
        Focus,          // pseudo position 0..100, AUTO flag = run AF
        Brightness,     // software, -100..100
        Contrast,       // software, 0..200 (100 = neutral)
        Saturation,     // software, 0..200 (100 = neutral)
        WhiteBalance,   // Kelvin of the nearest preset, AUTO flag = AWB
        Gain,           // ISO number, AUTO flag = Auto ISO
        Backlight,      // Auto Lighting Optimizer: 0 off, 1 low, 2 standard, 3 strong
        ExposureTime,   // shutter speed in 100 ns units (extended control)
        EvCompensation, // exposure compensation in 1/3 EV steps (extended control)
        WbPreset,       // KSCAMERA_EXTENDEDPROP_WBPRESET_* of the current white balance, 0 = none
        Flash,          // flash for photos: 0 off, 1 on (pop up the built-in flash), 2 auto (camera decides)
        Count
    };
    constexpr uint32_t kControlCount = static_cast<uint32_t>(Control::Count);

    constexpr LONG kFlagAuto = 0x1;   // KSPROPERTY_CAMERACONTROL_FLAGS_AUTO / VIDEOPROCAMP_FLAGS_AUTO
    constexpr LONG kFlagManual = 0x2; // ..._FLAGS_MANUAL

    struct ControlState
    {
        LONG available;     // 1 if the camera can apply the control in its current mode
        LONG min, max, step, def;
        LONG value;
        LONG flags;         // current: kFlagAuto or kFlagManual
        LONG caps;          // supported: kFlagAuto | kFlagManual
    };

    // Ranges used before the app has published the camera's real ones.
    inline ControlState DefaultControl(Control c)
    {
        switch (c)
        {
        case Control::Zoom:         return { 1, 100, 400, 10, 100, 100, kFlagManual, kFlagManual };
        case Control::Pan:          return { 1, -100, 100, 1, 0, 0, kFlagManual, kFlagManual };
        case Control::Tilt:         return { 1, -100, 100, 1, 0, 0, kFlagManual, kFlagManual };
        case Control::Exposure:     return { 0, -12, 5, 1, -5, -5, kFlagManual, kFlagManual };
        case Control::Iris:         return { 0, 35, 220, 1, 56, 56, kFlagManual, kFlagManual };
        case Control::Focus:        return { 1, 0, 100, 1, 50, 50, kFlagManual, kFlagAuto | kFlagManual };
        case Control::Brightness:   return { 1, -100, 100, 1, 0, 0, kFlagManual, kFlagManual };
        case Control::Contrast:     return { 1, 0, 200, 1, 100, 100, kFlagManual, kFlagManual };
        case Control::Saturation:   return { 1, 0, 200, 1, 100, 100, kFlagManual, kFlagManual };
        case Control::WhiteBalance: return { 1, 3200, 7000, 100, 5200, 5200, kFlagAuto, kFlagAuto | kFlagManual };
        case Control::Gain:         return { 1, 100, 6400, 100, 400, 400, kFlagAuto, kFlagAuto | kFlagManual };
        case Control::Backlight:    return { 1, 0, 3, 1, 2, 2, kFlagManual, kFlagManual };
        case Control::ExposureTime: return { 0, 2500, 300000000, 1, 333333, 333333, kFlagAuto, kFlagAuto | kFlagManual };
        case Control::EvCompensation: return { 0, -6, 6, 1, 0, 0, kFlagManual, kFlagManual };
        case Control::WbPreset:     return { 1, 0, 6, 1, 0, 0, kFlagManual, kFlagManual };
        case Control::Flash:        return { 1, 0, 2, 1, 0, 0, kFlagManual, kFlagManual };
        default:                    return {};
        }
    }

    enum class CommandType : uint32_t
    {
        SetControl = 1,     // control, value, flags
        FocusRelative = 2,  // value = -3..3 lens steps
        AutoFocus = 3,
        TakePhoto = 4,
        CapturePhoto = 5,   // value = request id; the app answers through photo* below
    };

    struct Command
    {
        LONG seq;           // written last; equals the ring index + 1 when the slot is valid
        uint32_t type;
        uint32_t control;
        LONG value;
        LONG flags;
    };

    struct FrameSlot
    {
        volatile LONG64 seq;    // seqlock: odd while being written
        uint32_t width, height, stride;
        uint32_t bytes;
        LONG64 qpc;             // capture time (QueryPerformanceCounter)
    };

    struct Shared
    {
        uint32_t magic;
        uint32_t version;
        uint32_t size;

        // ---- written by the app ----
        volatile LONG appPid;
        volatile LONG64 appHeartbeat;       // GetTickCount64() of the app
        volatile LONG cameraState;          // CameraState
        wchar_t cameraName[64];
        wchar_t statusText[96];             // shown on the placeholder frame
        volatile LONG statusSerial;         // bumps when cameraState/statusText changes
        volatile LONG64 frameSeq;          // sequence of the newest complete frame
        volatile LONG latestSlot;           // slot holding frameSeq
        FrameSlot slots[kSlots];
        volatile LONG controlsSerial;       // bumps when controls[] changes
        ControlState controls[kControlCount];
        volatile LONG commandRead;          // next command index the app will consume
        volatile LONG photoDone;            // request id of the photo now in photo[] (written last)
        volatile LONG photoResult;          // HRESULT of the capture (S_FALSE: live view frame instead)
        uint32_t photoBytes, photoWidth, photoHeight;

        // ---- written by the source ----
        volatile LONG sourcePid;
        volatile LONG streaming;            // number of running streams
        volatile LONG64 sourceHeartbeat;    // GetTickCount64() while streaming
        volatile LONG requestedWidth;
        volatile LONG requestedHeight;
        volatile LONG requestedFps;
        volatile LONG readingSlot;          // slot the source is copying (-1 none)
        volatile LONG commandWrite;         // next command index to write
        Command commands[kCommandSlots];

        // NV12 frames: Y plane (stride * height) followed by interleaved UV (stride * height / 2)
        uint8_t frames[kSlots][kMaxFrameBytes];
        uint8_t photo[kMaxPhotoBytes];      // JPEG of the latest photo request
    };

    constexpr uint32_t kSharedSize = static_cast<uint32_t>(sizeof(Shared));
}
