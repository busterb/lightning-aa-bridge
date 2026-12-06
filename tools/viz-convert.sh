#!/bin/bash
# Convert Uniqlock dance clips (VP8 .webm, assets/videos/Season N/) to the H.264 .mp4 files the visualiser plays (see src/viz/VizPlayer.h).
#   usage: tools/viz-convert.sh <Uniqlock assets/videos dir> <output dir>
# Names become s2-night-010.mp4 (season, kind day|night|midnight, number). "Hour" clips keep their name (s5-hour-14.mp4): the player runs one only when the clock reaches that hour.
# No audio, no B-frames and a short GOP (the player decodes straight through and paces the frames itself). Existing outputs are kept, so a re-run only does what is missing.
# The clips are Uniqlo's copyrighted media: keep the output out of the repository and install it with tools/viz-install.sh. Needs ffmpeg with libx264.
set -e
SRC="$1"; OUT="$2"
[ -d "$SRC" ] && [ -n "$OUT" ] || { echo "usage: $0 <Uniqlock assets/videos dir> <output dir>" >&2; exit 2; }
command -v ffmpeg >/dev/null || { echo "ffmpeg not found" >&2; exit 1; }
mkdir -p "$OUT"; export OUT
conv() {
  b=$(basename "$1" .webm); o=$(echo "$b" | tr 'A-Z' 'a-z' | sed -E 's/season ([0-9]+) - ([a-z]+) - ([0-9]+)/s\1-\2-\3/')
  [ -f "$OUT/$o.mp4" ] && return 0
  ffmpeg -loglevel error -y -i "$1" -an -c:v libx264 -preset medium -crf 23 -profile:v main -bf 0 -g 30 -pix_fmt yuv420p -movflags +faststart -f mp4 "$OUT/$o.mp4.part" && mv "$OUT/$o.mp4.part" "$OUT/$o.mp4"
}
export -f conv
find "$SRC" -name "Season [0-9]* - *.webm" -print0 | xargs -0 -n1 -P"$(sysctl -n hw.ncpu 2>/dev/null || nproc)" bash -c 'conv "$0"'
echo "$(ls "$OUT"/*.mp4 | wc -l) clips in $OUT ($(du -sh "$OUT" | cut -f1))"
