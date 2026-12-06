#!/bin/bash
# Copy the converted visualiser clips (tools/viz-convert.sh) to the Pi's viz_dir. Existing clips there are kept. No bridge restart is needed for the files themselves,
# but the Pi checks for clips when the bridge starts (the visualiser button only shows when the folder holds some): restart it once after the first install.
#   usage: tools/viz-install.sh <clips dir> [host, default f150bridge.local] [remote dir, default /opt/aa-bridge/viz]
set -e
SRC="$1"; HOST="${2:-f150bridge.local}"; DEST="${3:-/opt/aa-bridge/viz}"
ls "$SRC"/*.mp4 >/dev/null 2>&1 || { echo "usage: $0 <clips dir> [host] [remote dir]  (no .mp4 files in '$SRC')" >&2; exit 2; }
T=/tmp/viz-up-$$
ssh "$HOST" "rm -rf $T && mkdir $T"
rsync -a "$SRC"/ "$HOST:$T/"
ssh "$HOST" "sudo mkdir -p $DEST && sudo cp -n $T/*.mp4 $DEST/ && sudo chmod 644 $DEST/*.mp4 && rm -rf $T && echo \"\$(ls $DEST | wc -l) clips in $DEST (\$(du -sh $DEST | cut -f1))\""
