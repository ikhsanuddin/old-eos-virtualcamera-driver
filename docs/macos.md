# Using the camera as a webcam on macOS

macOS has nothing like Linux's v4l2loopback, so the simplest route without writing code goes through OBS:

1. gphoto2 reads the camera's live view over USB.
2. ffmpeg sends it to OBS over a local network stream.
3. OBS shows it as "OBS Virtual Camera", which every app can pick.

What you get is a plain webcam. The app lists it as "OBS Virtual Camera", not as the camera's own name. The
Windows-only extras are missing: camera settings can't be changed through the webcam, and there's no real-shutter
photo button.

A native macOS virtual camera would need a CoreMediaIO camera extension, signed and notarized through the Apple
Developer Program. That's not part of this project (yet).

I haven't tested this on a Mac. The usual snag is macOS's own camera daemon, described below.

## Install

With Homebrew:

```bash
brew install gphoto2 ffmpeg
brew install --cask obs
```

## Start the stream

Plug the camera in, switch it on and put the mode dial on P, Tv, Av or M. Then run:

```bash
./macos/start-stream.sh
```

The script first stops `ptpcamerad`, the macOS daemon that grabs cameras as soon as they're plugged in. Then it sends
the live view to `udp://127.0.0.1:5000`. Leave it running and stop it with Ctrl+C.

`ptpcamerad` can come back on its own. If gphoto2 says it "could not claim the USB device", run the script again.
It stops the daemon right before gphoto2 starts. On older macOS versions the daemon is called `PTPCamera`.

## Set up OBS (once)

1. In Sources, add a Media Source.
2. Untick "Local File".
3. Set Input to `udp://127.0.0.1:5000` and Input Format to `mpegts`.
4. Right-click the source, then Transform, then "Fit to screen".
5. In the Controls panel, click "Start Virtual Camera". The first time, macOS asks you to allow the OBS camera
   extension. Approve it in System Settings, then click "Start Virtual Camera" again.

From then on, pick "OBS Virtual Camera" in Zoom, Teams, FaceTime or the browser. OBS has to stay open while you use
it.

## Changing camera settings

While the stream runs, gphoto2 holds the camera, so use the dials on the camera. With the stream stopped, the same
gphoto2 commands as on Linux work:

```bash
gphoto2 --set-config iso=400
gphoto2 --set-config aperture=5.6
```

## Things that trip people up

- Set the camera's auto power off to "Off". Otherwise the camera switches itself off and the stream stops.
- If OBS shows nothing, check that the script is still running without errors. Then right-click the media source
  and pick "Restart".
- Expect a little more delay than on Windows or Linux, because the picture is encoded and decoded once on the way
  into OBS.
