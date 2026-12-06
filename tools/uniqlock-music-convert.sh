#!/bin/bash
# Convert Uniqlock's music (assets/music/*.ogg) to the .mp3 files the "Uniqlock" radio station plays (the Pi's GStreamer bundle has no Ogg/Vorbis plugins).
#   usage: tools/uniqlock-music-convert.sh <Uniqlock assets/music dir> <output dir>
# File names are kept ("03 - Season 2.mp3", "Night - 01 - Season 2.mp3", "Special - Hour - Season 2.mp3"): the player treats "Night" ones as night music and skips "Special".
# The music is copyrighted: keep the output out of the repository and install it with tools/music-install.sh. Needs ffmpeg with libmp3lame.
set -e
SRC="$1"; OUT="$2"
[ -d "$SRC" ] && [ -n "$OUT" ] || { echo "usage: $0 <Uniqlock assets/music dir> <output dir>" >&2; exit 2; }
command -v ffmpeg >/dev/null || { echo "ffmpeg not found" >&2; exit 1; }
mkdir -p "$OUT"
for f in "$SRC"/*.ogg; do
  o="$OUT/$(basename "$f" .ogg).mp3"; [ -f "$o" ] && continue
  ffmpeg -loglevel error -y -i "$f" -vn -c:a libmp3lame -q:a 3 -ar 48000 -ac 2 -f mp3 "$o.part" && mv "$o.part" "$o"
done
echo "$(ls "$OUT"/*.mp3 | wc -l) tracks in $OUT ($(du -sh "$OUT" | cut -f1))"
