#!/bin/sh
# Renders the loading screen's flyover (assets/loading/sinkhole.mpg) with the
# engine itself: one slow turn above the sinkhole, 900 frames (30 s at 30 fps),
# the last 16 frames blended into the first ones so the loop has no seam.
#
#   tools/make_loading_video.sh path/to/fve [work-dir]
#
# Needs python3 with numpy and ffmpeg. In the cloud (lavapipe) the render takes
# about 10 minutes at 1280x720; on a real GPU, seconds. The work dir needs
# about 3 GB for the frames.
set -eu
FVE=${1:?usage: make_loading_video.sh path/to/fve [work-dir]}
WORK=${2:-/tmp/fve-loading-video}
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$WORK"
# 200 frames still for the light to settle, then one turn of 900 frames around
# the hole's axis (64, 64), 38 m out and 284 m up (15 m above the jungle
# floor), looking 32 degrees down; 16 more frames for the crossfade.
"$FVE" --headless --world sinkhole --width 1280 --height 720 --frames 1116 --mute \
    --camera 64,284,102,180,-32 --orbit 64,64,38,284,900,200 --snap-every 1 \
    --screenshot "$WORK/o.ppm"
python3 -I "$HERE/loading_video_loop.py" "$WORK" > "$WORK/raw.rgb"
# MPEG-1 for pl_mpeg; 960x540 at 2 Mbit/s keeps it near 7.5 MB (the background
# is darkened under the text, so it needs no more).
ffmpeg -loglevel error -y -f rawvideo -pix_fmt rgb24 -s 1280x720 -r 30 -i "$WORK/raw.rgb" \
    -vf scale=960x540:flags=lanczos -c:v mpeg1video -b:v 2M -maxrate 2M -bufsize 4M -g 30 -bf 2 -an \
    -f mpeg "$HERE/../assets/loading/sinkhole.mpg"
echo "Wrote assets/loading/sinkhole.mpg"
