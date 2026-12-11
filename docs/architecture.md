# How it fits together

The goal: an older Canon EOS body (built against a 550D) behaves like a normal webcam, with no Canon software. It
shows up when the camera is plugged in and disappears when it's unplugged. Its settings are reachable through the
standard Windows camera controls, and the rest through the app's own control panel.

## Tray app (CanonOldEosCamera.exe)

Runs as the signed-in user and starts at logon. It watches for the camera (WPD device interface arrival and removal,
USB vendor 04A9), opens it through WPD and speaks Canon EOS PTP to it. See [protocol-notes.md](protocol-notes.md).

When the camera connects, the app creates the virtual camera with `MFCreateVirtualCamera` (session lifetime, current
user) and removes it again on disconnect. Live view only runs while a client is streaming, which the media source
reports through shared memory. The 550D sends live view as 1056x704 JPEGs. The app decodes them with WIC, crops and
scales them to the size the client asked for, and writes NV12 into shared memory.

The app also carries out control requests, both from the media source and from the control panel.

## Control panel (CanonOldEosCameraPanel.exe)

A WinUI 3 app in C++/WinRT, unpackaged and self-contained (it ships its own Windows App SDK runtime in the `panel`
folder). It's a separate process because the WinUI runtime costs around 135 MB of memory, and the tray app runs all
day. The panel only runs while its window is open.

The tray app creates `Local\CanonOldEosCamera.Panel.v1` at startup, guarded by the mutex
`Local\CanonOldEosCamera.Panel.Lock.v1` (see `src/common/PanelIpc.h`). A header holds the tray app's PID and window,
the connected panel's window and two sequence numbers. After it comes the snapshot (camera state, every property with
its label and the values the camera currently allows, the image controls) and then the latest live view frame as
BGRA. The panel polls the sequence numbers every 33 ms. Commands go the other way as `WM_COPYDATA` to the tray app's
window: Hello and Bye, autofocus, focus steps, take photo, flash, magnify, set property, set image control and reset.

Live view runs while a panel is connected, as it does while a webcam client streams. The tray app watches the panel
process and turns live view off when it goes away, however it exits. The panel notices when the tray app goes away and
offers to start it again.

The layout is done in code (`UpdateLayoutMode`). In a wide landscape window the live view sits on the left, as tall as
the window allows, with the settings cards in one or more columns on the right. In a narrow or portrait window the live
view is on top, pinned while there's room for the settings to scroll underneath, otherwise scrolling along with them.
The cards are spread over as many columns as fit, shortest column first.

Visual Studio's C++ XAML integration comes with its WinUI workload, which the Build Tools don't have. The project
hooks the two XAML compiler passes in itself (see the end of `CanonOldEosCameraPanel.vcxproj`), so it builds with
the Build Tools and plain MSBuild.

## Media source (CanonOldEosCameraSource.dll)

A Media Foundation custom media source: an in-proc COM server registered in HKLM. Frame Server loads it (svchost,
LocalService), and so do the camera monitor and some client apps. The structure follows smourier/VCamSample (MIT):
an `IMFActivate` creates the `MediaSource` (`IMFMediaSourceEx`, `IMFGetService`, `IKsControl`,
`IMFSampleAllocatorControl`), which owns the streams. It's written with WRL, plus a few WIL-style error macros of its
own in `Common.h`.

Stream 0 is the video: NV12 from 640x360 up to 1920x1080, plus YUY2 and RGB32 at a couple of sizes, all at 30 fps.
Frames come from shared memory. Without a frame it draws a placeholder card with the app's status text. Stream 1 is
the photo stream, described below.

`IKsControl` answers the legacy sets and the extended controls and forwards every change to the app. Reads report
the camera's current values and ranges.

- `PROPSETID_VIDCAP_CAMERACONTROL`: zoom, pan and tilt (digital), exposure, iris, focus.
- `PROPSETID_VIDCAP_VIDEOPROCAMP`: white balance, gain (ISO), and brightness, contrast and saturation (in software).
- `KSPROPERTYSETID_ExtendedCameraControl`: exposure mode, ISO, EV compensation, white balance, focus mode and state,
  zoom, flash, photo mode.

## Shared memory (src/common/Ipc.h)

Frame Server runs in session 0 as LocalService, so everything lives in the `Global\` namespace. Creating global
objects takes SeCreateGlobalPrivilege. LocalService has it; a normal user process doesn't. So the media source
creates the section and events as soon as Frame Server loads it, and the unelevated app opens them. The DACL lets
the interactive user write, and a low integrity label lets a medium-integrity process in. When it runs elevated,
the app can create the section itself.

The layout has these parts:
- a header with the version, heartbeats, camera state and status text
- the control table, holding the current value, range and flags of each control
- a command ring from the source to the app
- three NV12 frame slots guarded by a seqlock
- a 24 MB buffer for the photo JPEG

The object names carry the layout version (`.v3`). Bump it whenever the layout changes. Otherwise a fresh app and
a DLL that Frame Server still has loaded will disagree about the layout.

## Photos from Windows

Frame Server never sends `KS_VideoControlFlag_Trigger` to a virtual camera. MediaCapture
(`CapturePhotoToStreamAsync`, `LowLagPhotoCapture`, the shutter button in Windows Camera) starts stream 1 instead,
and calls `RequestSample` once per photo. So each sample request counts as one shutter release. Preparing a LowLag
capture doesn't start the stream, so it doesn't take a picture.

Stream 1 is an independent `PINNAME_IMAGE` stream, MJPG 5184x3456 (the 550D's full size; the JPEG it carries can be
smaller), deselected by default. For each request:

1. `PhotoStream` sends `CapturePhoto(id)` to the app and waits up to 60 s.
2. The app runs `EosCamera::CaptureToPc`. It cancels any AF still running, points `CaptureDestination` at the PC,
   releases the shutter and downloads the JPEG and CR2. The camera may report busy while it sets the destination,
   so the app retries. If the release is refused for lack of focus, it presses again with `RemoteReleaseOn(3, 1)`,
   a full press without AF.
3. The app saves the originals to `Pictures\<camera name>` and hands the JPEG back.
4. With no JPEG, the app answers with a fresh live view frame (`S_FALSE`). With no answer at all, the stream raises
   `MEError`. Either way the client isn't left waiting.

Flash goes through `FLASHMODE` (extended property 9), which maps to `Control::Flash`. "On" pops up the built-in
flash (0x9131) before the shot. The flash can't be pushed down over USB. So "off" sets the camera's "Flash firing"
menu setting (`StroboFiring` 0xD1DC: 0 enable, 1 disable) to 1 for that shot, and restores it afterwards. Right
after a client's AF the camera tends to report busy. So the app cancels AF and keeps retrying the write until the
camera takes it. I checked the EXIF with the flash up: "off" gives "not fired", and "on" gives "fired". Value 2 is
accepted, but the flash still fires in M mode.

Two Frame Server details took a while to find:
- The source answers `Set = GUID_NULL` with `KSPROPERTY_TYPE_SETSUPPORT` by listing its property sets. The pipeline
  asks for that list before it uses the sets.
- When the photo stream starts, the source restarts the video stream that's already running. Restarting it for real
  throws away the sample requests the pipeline already made, and the preview freezes. So a running stream whose
  format hasn't changed just carries on.

For debugging, `HKLM\SOFTWARE\Canon Old EOS Camera Driver` takes a DWORD `NoPhotoStream=1` or `NoProfile=1`. Restart the
FrameServer service after changing either.

## Plugging and unplugging

The app removes the virtual camera when the camera disconnects and recreates it when the camera comes back, about
0.4 s later. I tested this by power-cycling the camera's hub port (`IOCTL_USB_HUB_CYCLE_PORT`,
`tools/scripts/usb-cycle.ps1`), which drops the device off the bus just like pulling the cable.

Windows derives the virtual camera's device ID from its name and the source CLSID. If a client still holds the old
device open after a removal, that ID stays blocked until the client lets go. To get around that, the source is
registered under a few alias CLSIDs too, and the app falls back to one of them.
`HKCU\Software\Canon Old EOS Camera Driver\VirtualCameraSource` remembers which one worked last, to keep the device ID stable.
That matters because apps like Windows Camera remember the camera by its ID.

## Build and install

`build.ps1` finds Visual Studio 2022 with vswhere and builds Release x64 with CMake and Ninja into
`out\build-Release`. It then fetches the control panel's NuGet packages into `out\packages` (once), builds the panel
with MSBuild and copies it to `out\build-Release\panel` without the build leftovers. `install.ps1` runs elevated. It copies the binaries and the panel folder to `C:\Program Files\Canon Old EOS Camera Driver`,
because LocalService can't read your user profile. It also registers the DLL in HKLM and adds the tray app to
HKCU Run.
