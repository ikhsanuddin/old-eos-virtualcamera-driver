#!/usr/bin/env bash
# Streams a Canon EOS camera's live view into a v4l2loopback device, so apps see it as a webcam.
# It waits for the camera, and starts again after the camera is unplugged and plugged back in.
# Usage: start-webcam.sh [/dev/videoN]   (default /dev/video10, see docs/linux.md)
set -u
DEVICE="${1:-/dev/video10}"

if [ ! -e "$DEVICE" ]; then
    echo "$DEVICE doesn't exist. Load v4l2loopback first (see docs/linux.md)." >&2
    exit 1
fi
for tool in gphoto2 ffmpeg; do
    command -v "$tool" >/dev/null || { echo "$tool is not installed." >&2; exit 1; }
done

trap 'exit 0' INT TERM

while true; do
    if gphoto2 --auto-detect | grep -qi canon; then
        echo "Camera found, streaming to $DEVICE. Press Ctrl+C to stop."
        gphoto2 --stdout --capture-movie \
            | ffmpeg -hide_banner -loglevel error -f mjpeg -i - \
                -vcodec rawvideo -pix_fmt yuv420p -f v4l2 "$DEVICE"
        echo "Stream ended. Waiting for the camera..."
    fi
    sleep 3
done
