# old-eos-virtualcamera-driver

Turns an older Canon EOS DSLR into an ordinary Windows 11 webcam. No Canon software needed. Built on a Canon EOS 550D
(Rebel T2i / Kiss X4), but it picks up any Canon camera Windows sees over USB, so other EOS bodies from the same era
(such as the 1100D) might work. None of those is tested yet.

Plug the camera in and it shows up under its own name (for example "Canon EOS 550D") in Windows Camera, Teams, Zoom,
OBS and the browser. Unplug it and it's gone. The camera's own controls come along too, so the photo button in
Windows Camera takes a real full-resolution picture.

I wanted to use my old 550D as a webcam, and Canon's EOS Webcam Utility never kept a stable connection for me. So
this is my own version: a small tray app that talks to the camera over USB, and a virtual camera that Windows treats
like any other webcam.

![The control panel, with live view off](docs/images/control-panel.png)

## Contents

- [Features](#features)
- [Install](#install)
- [Usage](#usage)
- [Linux and macOS](#linux-and-macos)
- [Troubleshooting](#troubleshooting)
- [How it works](#how-it-works)
- [Test tools](#test-tools)
- [Disclaimer](#disclaimer)

## Features

### Video

- Live video from the camera's live view, up to 1920x1080 at 30 fps.
- Live view only runs while an app is actually using the webcam.
- The webcam comes and goes with the camera. After a replug it's back in under a second.

### Photos and flash

- The photo button in Windows Camera (or anything using the MediaCapture photo APIs) fires the real shutter. The app
  gets the camera's full-size JPEG (5184x3456 on the 550D).
- The original files are saved to `Pictures\<camera name>` (for example `Pictures\Canon EOS 550D`), RAW too if the
  camera is set to RAW+JPEG.
- When AF can't lock in the dark, it takes the shot without AF instead of failing.
- Flash on pops up the built-in flash. Nothing can push the flash back down over USB, so flash off turns off the
  camera's "Flash firing" setting for that one shot and puts it back afterwards.

### Camera controls

The usual Windows camera controls change settings on the camera itself:

| Windows control | What it does on the camera |
|---|---|
| Focus | Runs AF, or drives the lens for manual focus. "Continuous" is a one-shot AF too, since the 550D has no continuous AF in live view |
| ISO (Gain) | Auto ISO, or 100 to 6400 |
| Exposure | Shutter speed, in Tv or M mode |
| Iris | Aperture, in Av or M mode |
| White balance | Auto, Kelvin or a preset (daylight, cloudy, tungsten, fluorescent, flash, shade) |
| Exposure compensation | ±2 EV in 1/3 stops |
| Zoom, pan, tilt | Digital crop of the live view |
| Brightness, contrast, saturation | Done in software |

In Windows Camera they show up as the pro controls on the left: flash, timer, zoom, white balance, focus, ISO, shutter
speed and exposure compensation. The screenshot was taken with the lens cap on, which is why the preview is black and
auto ISO went up to 6400.

![Windows Camera using the 550D, lens cap on](docs/images/windows-camera.png)

The control panel has everything else the camera reports: picture style, metering, drive mode, ALO, image quality and
so on. Right-click the tray icon and pick "Open control panel".

### Tested on

- Canon EOS 550D on a dummy battery.
- Windows 11 build 26300.
- Windows Camera, plus WinRT, DirectShow and Media Foundation test clients.

## Install

### Requirements

- Windows 11 22H2 or later (for `MFCreateVirtualCamera`).
- Only to build it yourself: Visual Studio 2022 or its Build Tools, with the C++ workload and the Windows SDK
  10.0.26100.

### With the installer

Download `old-eos-virtualcamera-driver-<version>-setup.exe` from the Releases page and run it. To remove it later,
go to Settings > Apps > Installed apps and uninstall Canon Old EOS Camera Driver.

The installer isn't code-signed, so SmartScreen may warn about it. Click "More info", then "Run anyway".

### Build from source

```powershell
.\build.ps1                 # Release build in out\build-Release
.\build.ps1 -Installer      # same, plus the setup exe in out\installer (needs Inno Setup 6)
.\install.ps1               # or install the build directly, from an elevated PowerShell
```

`install.ps1 -Uninstall` removes a direct install. `build.ps1` also takes `-Config Debug`, `-Clean` and
`-VsRoot <path>`, and `install.ps1` takes `-Config` and `-NoStart`. The installer script is
`installer\CanonOldEosCamera.iss`.

### What gets installed

- The app and the media source go to `C:\Program Files\Canon Old EOS Camera Driver`. The DLL can't live in your
  user profile, because Frame Server loads it as LocalService.
- The media source is registered in HKLM.
- Logs go to `C:\ProgramData\Canon Old EOS Camera Driver\logs`, and they stay there after an uninstall.
- The tray app is added to your startup apps.
- Frame Server keeps the DLL loaded, so installing or uninstalling stops that service first. It starts again by
  itself the next time an app opens a camera.

## Usage

1. Install it once. The tray app starts with Windows from then on.
2. Plug in the camera and switch it on.
3. Pick the camera (for example "Canon EOS 550D") in whatever app you're using.

For full control, put the mode dial on P, Tv, Av or M. Aperture only changes in Av or M, and shutter speed only in Tv
or M. The mode dial decides that, not the software.

## Linux and macOS

The app itself is Windows-only. On Linux and macOS you can still use the camera as a plain webcam with existing
tools, without camera controls or the real-shutter photo button:

- [docs/linux.md](docs/linux.md): gphoto2, ffmpeg and v4l2loopback, with a script that waits for the camera and a
  systemd service to start it at login.
- [docs/macos.md](docs/macos.md): gphoto2 and ffmpeg into OBS, which shows up in apps as "OBS Virtual Camera".

Neither has been tested on real hardware yet.

## Troubleshooting

**Windows Camera hangs on its splash screen.** It's probably trying to reopen the last camera it used. For me that was
a phone camera through Phone Link that wasn't streaming. Either connect that phone and switch cameras in the app, or
close Windows Camera and run `tools\scripts\wincam-setcam.ps1` to make it start with the Canon. The script backs up
the app's settings first.

**A photo comes out small and soft.** The camera refused the shot and you got a live view frame instead. Usually
that's the card, the mode dial or the battery. `app.log` has the exact reason.

**The flash keeps firing.** Set flash to off in the app, or push the flash down by hand.

### Logs

Logs are in `C:\ProgramData\Canon Old EOS Camera Driver\logs`: `app.log` for the tray app and `source.log` for the
media source.

### Debug switches

Both are DWORD values set to 1 under `HKLM\SOFTWARE\Canon Old EOS Camera Driver`. Restart the FrameServer service
afterwards.

| Value | Effect |
|---|---|
| `NoPhotoStream` | Hides the photo stream |
| `NoProfile` | Drops the camera profile |

## How it works

```mermaid
flowchart LR
    cam["Canon EOS camera"] -- USB --> wpd["WPD/MTP driver<br/>(built into Windows)"]
    wpd -- "Canon EOS PTP" --> app["CanonOldEosCamera.exe<br/>(tray app)"]
    app -- "live view frames" --> src["CanonOldEosCameraSource.dll<br/>(media source)"]
    src -. "control and photo requests" .-> app
    src --> fs["Frame Server"]
    fs --> apps["Windows Camera, Teams,<br/>Zoom, OBS, browsers"]
```

**`CanonOldEosCamera.exe`** speaks Canon's PTP extensions through the WPD driver Windows already loads for the camera,
so there's no driver to install. It handles live view, properties, events and capture-to-PC. While the camera is
connected it registers a virtual camera with `MFCreateVirtualCamera`, decodes live view frames into shared memory and
acts on control and photo requests.

**`CanonOldEosCameraSource.dll`** is the media source that Windows' Frame Server loads for that virtual camera. It
has a video stream and a separate photo stream. It answers the standard camera properties (the old `VideoProcAmp` /
`CameraControl` sets and the newer extended camera controls) by passing them to the app.

The app runs in your desktop session and the DLL runs in session 0 under Frame Server, so they talk through shared
memory and events in the `Global\` namespace (`Global\CanonOldEosCamera.*`).

More detail:

- [docs/architecture.md](docs/architecture.md): the design and the odd corners of Frame Server.
- [docs/protocol-notes.md](docs/protocol-notes.md): the Canon PTP details.

## Test tools

- `tools/vcamtest` opens the webcam like any app would. It measures the frame rate, dumps the controls and can set a
  few (`--set-iris`, `--set-brightness`).
- `tools/ptptest` talks to the camera directly over PTP.
- `tools/scripts` has the PowerShell scripts I used for testing:

| Script | What it does |
|---|---|
| `photo-test.ps1` | Takes photos through WinRT MediaCapture, optionally with flash, low-lag capture or a running preview |
| `winrt-controls.ps1` | Opens the webcam through WinRT and prints (or with `-Set`, changes) the camera controls |
| `init-variants.ps1` | Tries MediaCapture initialization the way Windows Camera does, one variation at a time |
| `usb-cycle.ps1` | Power-cycles the camera's USB port to fake an unplug and replug. Needs admin |
| `wincam-setcam.ps1` | Points Windows Camera's remembered camera at another one |
| `wincam-uia.ps1` | Inspects and drives Windows Camera through UI Automation |
| `plm.ps1` | Stops Windows suspending the Windows Camera app, for testing |
| `keep-display.ps1` | Keeps the display on for a while |

## Disclaimer

A hobby project with no connection to Canon. It doesn't use the EDSDK or EOS Webcam Utility. Canon and EOS are
trademarks of Canon Inc. It controls a real camera (shutter, flash, focus motor), so use it at your own risk.
