# Using the camera as a webcam on Linux

The Windows app doesn't run on Linux, and you don't need it there. Three standard tools do the job:

- gphoto2 reads the camera's live view over USB.
- ffmpeg converts it.
- v4l2loopback creates a virtual webcam device.

What you get is a plain webcam that works in Zoom, Teams, Chrome, Firefox and OBS. The Windows-only extras are
missing:
- The camera's settings can't be changed through the webcam. Use the camera's dials, or gphoto2 while the stream is
  stopped.
- There is no real-shutter photo button.

This works with any Canon EOS body that gphoto2 supports live view for, including the 550D and 1100D.

I haven't tested this page on my own setup yet. It's the usual gphoto2 + v4l2loopback recipe, adapted to this
camera.

## Install

Debian, Ubuntu and derivatives:

```bash
sudo apt install gphoto2 ffmpeg v4l2loopback-dkms
```

Fedora (v4l2loopback and the full ffmpeg come from RPM Fusion):

```bash
sudo dnf install gphoto2 ffmpeg v4l2loopback
```

Arch:

```bash
sudo pacman -S gphoto2 ffmpeg v4l2loopback-dkms linux-headers
```

If Secure Boot is on, the v4l2loopback kernel module has to be signed before the kernel will load it. On Debian and
Ubuntu, the DKMS install offers to set up a key (MOK) and asks you to confirm it on the next boot.

## Check that gphoto2 sees the camera

Plug the camera in, switch it on and put the mode dial on P, Tv, Av or M. Then:

```bash
gphoto2 --auto-detect
```

It should list something like `Canon EOS 550D   usb:001,005`.

If gphoto2 later says "Could not claim the USB device", your desktop got to the camera first. GNOME's gvfs mounts
cameras automatically. Unmount the camera in the file manager, or run:

```bash
gio mount -s gphoto2
```

## Create the virtual webcam

```bash
sudo modprobe v4l2loopback video_nr=10 exclusive_caps=1 card_label="Canon EOS"
```

This creates `/dev/video10`. `exclusive_caps=1` matters, because without it Chrome and other WebRTC apps don't treat
the device as a camera.

To have it after every reboot, create two files:

```bash
echo v4l2loopback | sudo tee /etc/modules-load.d/v4l2loopback.conf
echo 'options v4l2loopback video_nr=10 exclusive_caps=1 card_label="Canon EOS"' | sudo tee /etc/modprobe.d/v4l2loopback.conf
```

## Start the stream

```bash
./linux/start-webcam.sh
```

The script waits for the camera and streams to `/dev/video10`. After you unplug and replug the camera, it picks the
camera up again. Stop it with Ctrl+C. The same thing as a one-liner, without the waiting:

```bash
gphoto2 --stdout --capture-movie | ffmpeg -f mjpeg -i - -vcodec rawvideo -pix_fmt yuv420p -f v4l2 /dev/video10
```

Start the stream before you open the video app. With `exclusive_caps=1` the device only shows up as a camera once
something is writing to it.

The picture is the camera's live view size, 1056x704 on the 550D (3:2). Most apps crop it to 16:9 on their own. If
you'd rather send 1280x720, add a filter to the ffmpeg part:

```bash
... | ffmpeg -f mjpeg -i - -vf "crop=1056:594,scale=1280:720" -vcodec rawvideo -pix_fmt yuv420p -f v4l2 /dev/video10
```

## Start it at login

The repo has a systemd user service that keeps the script running while you're logged in:

```bash
mkdir -p ~/.local/bin ~/.config/systemd/user
cp linux/start-webcam.sh ~/.local/bin/canon-webcam.sh
cp linux/canon-webcam.service ~/.config/systemd/user/
systemctl --user daemon-reload
systemctl --user enable --now canon-webcam.service
```

Check on it with `systemctl --user status canon-webcam` and `journalctl --user -u canon-webcam -f`.

## Changing camera settings

While the stream runs, gphoto2 holds the camera, so use the dials on the camera. To change settings over USB, stop
the stream first. Then use gphoto2:

```bash
gphoto2 --list-config                    # everything the camera offers
gphoto2 --get-config iso                 # current value and choices
gphoto2 --set-config iso=400
gphoto2 --set-config aperture=5.6
gphoto2 --set-config shutterspeed=1/60
```

## Things that trip people up

- Set the camera's auto power off to "Off". Otherwise the camera switches itself off and the stream stops.
- If the picture is black, check the lens cap and the mode dial. Movie mode and scene modes can behave differently
  from P, Tv, Av and M.
- If "Canon EOS" doesn't appear in an app, start the stream first, then restart the app.
- If the kernel module doesn't load and dmesg says "Key was rejected by service", Secure Boot is blocking the
  unsigned module. See Install above.
