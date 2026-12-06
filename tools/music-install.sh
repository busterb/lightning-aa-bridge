#!/bin/bash
# Copy the converted Uniqlock music (tools/uniqlock-music-convert.sh) to the Pi's uniqlock_dir. Existing files are kept. The bridge looks for tracks when it starts
# (and on a station refresh): restart it once after the first install so "Uniqlock" appears in the radio's station list.
#   usage: tools/music-install.sh <tracks dir> [host, default f150bridge.local] [remote dir, default /opt/aa-bridge/music]
set -e
SRC="$1"; HOST="${2:-f150bridge.local}"; DEST="${3:-/opt/aa-bridge/music}"
ls "$SRC"/*.mp3 >/dev/null 2>&1 || { echo "usage: $0 <tracks dir> [host] [remote dir]  (no .mp3 files in '$SRC')" >&2; exit 2; }
T=/tmp/music-up-$$
ssh "$HOST" "rm -rf $T && mkdir $T"
rsync -a "$SRC"/ "$HOST:$T/"
ssh "$HOST" "sudo mkdir -p $DEST && sudo cp -n $T/*.mp3 $DEST/ && sudo chmod 644 $DEST/*.mp3 && rm -rf $T && echo \"\$(ls $DEST | wc -l) tracks in $DEST (\$(du -sh $DEST | cut -f1))\""
