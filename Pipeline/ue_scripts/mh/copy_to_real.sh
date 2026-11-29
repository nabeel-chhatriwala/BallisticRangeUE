#!/bin/bash
# W9 MHGEN: copy generated MetaHuman face packages from MHGen into the REAL project Content (same /Game paths, so
# references stay valid). Never while the user's game runs. Skips the creator character assets (MHC_*: editor-only
# source data with texture sources, not referenced by the assembled face) and _dev.
#   copy_to_real.sh <folder under BRHumanMH: m01h|f01h|...|_test|Common> [...]
set -u
SRC=/mnt/c/Users/confido_employee/ue_mhgen/MHGen/Content/BRHumanMH
DST=/mnt/c/Users/confido_employee/BallisticRangeUE/Content/BRHumanMH
if ~/tools/bin/br-job status 2>/dev/null | head -1 | grep -q "user game: on"; then
  echo "user game is ON - not copying"; exit 3
fi
mkdir -p "$DST"
for f in "$@"; do
  [ -d "$SRC/$f" ] || { echo "missing $SRC/$f"; continue; }
  case "$f" in _dev) echo "skip _dev"; continue;; esac
  mkdir -p "$DST/$f"
  # the assembled MetaHuman body (MH_<v>/Body) and its actor BP are not used by the game (BR body); skip them
  rsync -a --delete --exclude 'MHC_*' --exclude 'Body/' --exclude 'BP_MH_*' "$SRC/$f/" "$DST/$f/"
  n=$(find "$DST/$f" -name '*.uasset' | wc -l); sz=$(du -sh "$DST/$f" | cut -f1)
  echo "$(date +%T) copied $f -> $DST/$f ($n uassets, $sz)"
done
