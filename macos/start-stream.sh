#!/usr/bin/env bash
# Sends a Canon EOS camera's live view to udp://127.0.0.1:<port> for OBS to pick up (see docs/macos.md).
# Usage: start-stream.sh [port]   (default 5000)
set -u
PORT="${1:-5000}"
for tool in gphoto2 ffmpeg; do
    command -v "$tool" >/dev/null || { echo "$tool is not installed (brew install $tool)." >&2; exit 1; }
done

# macOS's own camera daemon grabs the camera as soon as it's plugged in. gphoto2 can't open it until that's gone.
killall -9 ptpcamerad 2>/dev/null

echo "Streaming to udp://127.0.0.1:$PORT. Press Ctrl+C to stop."
gphoto2 --stdout --capture-movie \
    | ffmpeg -hide_banner -loglevel error -f mjpeg -i - \
        -c:v libx264 -preset ultrafast -tune zerolatency -pix_fmt yuv420p \
        -f mpegts "udp://127.0.0.1:$PORT"
