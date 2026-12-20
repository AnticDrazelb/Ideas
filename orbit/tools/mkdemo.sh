#!/bin/sh
# The simulator's demo film (tools/demo.orbf): a dive into the Mandelbrot
# set, drawn by ffmpeg, with a few subtitles. Needs ffmpeg and node.
set -e
cd "$(dirname "$0")"
t=$(mktemp -d)
ffmpeg -v error -y -f lavfi -i "mandelbrot=size=352x200:rate=24:end_scale=0.002" -t 12 -c:v libx264 -crf 18 -pix_fmt yuv420p "$t/dive.mp4"
cat > "$t/dive.srt" <<'S'
1
00:00:00,500 --> 00:00:03,500
A film, on an iPod nano.

2
00:00:05,000 --> 00:00:08,500
Turn the wheel for the volume;
hold Next to fast-forward.

3
00:00:09,500 --> 00:00:11,800
MENU keeps your place.
S
node mkfilm.js "$t/dive.mp4" demo.orbf --rate 20000 --subs "$t/dive.srt"
rm -rf "$t"
