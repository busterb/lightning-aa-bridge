#!/bin/bash
# Copy the art gallery's pictures (JPEG / PNG) to the Pi's gallery_dir. Files already there are skipped (same size and time), and an interrupted copy is simply run again. No bridge restart is
# needed for the files themselves, but the Pi checks for pictures when the bridge starts (the gallery button only shows when the folder holds some): restart it once after the first install.
# The copy goes straight to the destination (the Pi's /tmp is RAM, too small for hundreds of MB). The pictures are never part of this repository.
#   usage: tools/gallery-install.sh <pictures dir> [host, default f150bridge.local] [remote dir, default /opt/aa-bridge/gallery]
set -e
SRC="$1"; HOST="${2:-f150bridge.local}"; DEST="${3:-/opt/aa-bridge/gallery}"
ls "$SRC"/*.[jJpP][pPnN][gG] >/dev/null 2>&1 || { echo "usage: $0 <pictures dir> [host] [remote dir]  (no .jpg/.png files in '$SRC')" >&2; exit 2; }
ssh "$HOST" "sudo mkdir -p '$DEST'"
rsync -a --partial-dir=.rsync-partial --rsync-path="sudo rsync" --chmod=D755,F644 --include='*.[jJpP][pPnN][gG]' --exclude='*' "$SRC"/ "$HOST:$DEST/"
ssh "$HOST" "echo \"\$(ls '$DEST' | wc -l) pictures in $DEST (\$(du -sh '$DEST' | cut -f1))\""
