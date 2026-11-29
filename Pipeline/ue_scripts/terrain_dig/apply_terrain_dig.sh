#!/bin/bash
# TERRAIN (wave 3): applies the terrain-dig content to the REAL project (run by LEAD after the user's game is closed).
#
#   apply_terrain_dig.sh            copy mode (default): Range_Terrain.umap + /Game/BRTerrain from the TERRAIN shadow
#   apply_terrain_dig.sh --dry-run  only checks / prints what it would do
#   apply_terrain_dig.sh --regen    re-run the content script on the real project instead of copying (use when the real
#                                   Range_Terrain.umap changed since the TERRAIN shadow copy was taken, i.e. copy mode
#                                   refuses): builds /Game/BRTerrain from the CURRENT landscape materials, assigns the masked
#                                   dig materials to Landscape_RangeNear / Landscape_Range, rebuilds the near landscape's
#                                   Nanite mesh, saves Range_Terrain (needs the real module built with the current Source:
#                                   it uses URangeEnv2Library / URangeTerrainEditorLibrary, already there)
#
# What changes in the real project: Content/Maps/Range_Terrain.umap (landscape material references + the near landscape's
# rebuilt Nanite mesh) and the NEW folder Content/BRTerrain (masked landscape materials, hole-mask render targets, MPC,
# patch material). M_RangeLandscape / M_RangeLandscape_Hole / MI_RangeBerm are NOT modified (berms keep the opaque one).
# Idempotent: a package already equal to the shadow's version is skipped. Refuses when the real Range_Terrain differs from
# both the hash recorded when the shadow was copied (real_hashes_t0.txt) and the shadow result, or when a UE process has
# the real project open. Every real file it replaces is first copied to C:\Users\confido_employee\ue_backups\terrain_dig_<date>\.
# The C++ (Source/BallisticRangeUE/TerrainDig/**) and Config/BRData/terrain.json + Materials/terrain.json are already in
# the real tree: rebuild the real module as usual. Without this content the game keeps soil hits FX-only
# (terrain.json requireContent).
# Undo: copy the backup's Range_Terrain.umap back and delete Content/BRTerrain.
set -u
REAL=/mnt/c/Users/confido_employee/BallisticRangeUE
SHADOW=/mnt/c/Users/confido_employee/ue_shadow_dest_terrain/BallisticRangeUE
HERE=/mnt/c/Users/confido_employee/ue_scripts/terrain_dig
T0=$HERE/real_hashes_t0.txt
STAMP=$(date +%Y%m%d_%H%M%S)
BK=/mnt/c/Users/confido_employee/ue_backups/terrain_dig_$STAMP
MODE=copy; DRY=0
for a in "$@"; do
  case $a in --dry-run) DRY=1 ;; --regen) MODE=regen ;; *) echo "unknown arg $a"; exit 2 ;; esac
done
PKGS="Content/Maps/Range_Terrain.umap"
UNCHANGED="Content/Range/Materials/M_RangeLandscape.uasset Content/Range/Materials/M_RangeLandscape_Hole.uasset Content/Range/Materials/MI_RangeBerm.uasset"

# 1. nobody may have the real project open (the user's game, the editor, a commandlet)
open=$(powershell.exe -NoProfile -c "Get-CimInstance Win32_Process | Where-Object { \$_.Name -like 'UnrealEditor*' -and \$_.CommandLine -like '*\\BallisticRangeUE\\BallisticRangeUE.uproject*' -and \$_.CommandLine -notlike '*ue_shadow*' } | ForEach-Object { \$_.ProcessId }" 2>/dev/null | tr -d '\r' | xargs)
if [ -n "$open" ]; then echo "REFUSED: UE process(es) $open have the real project open - close the game / editor first"; exit 3; fi
[ -f "$T0" ] || { echo "REFUSED: $T0 missing"; exit 4; }

h() { sha256sum "$1" 2>/dev/null | cut -d' ' -f1; }
t0of() { grep -E " $1\$" "$T0" | head -1 | cut -d' ' -f1; }

if [ $MODE = copy ]; then
  todo=""
  for p in $PKGS; do
    r=$(h "$REAL/$p"); s=$(h "$SHADOW/$p"); t=$(t0of "${p#Content/}")
    if [ -z "$s" ]; then echo "REFUSED: shadow $p missing"; exit 5; fi
    if [ "$r" = "$s" ]; then echo "ok (already applied): $p"; continue; fi
    if [ "$r" != "$t" ]; then
      echo "REFUSED: real $p changed since the TERRAIN shadow copy (real $r, recorded $t). Use --regen."; exit 6
    fi
    todo="$todo $p"
  done
  # the shadow must not depend on changed versions of the shared landscape materials (they are read, never written)
  for p in $UNCHANGED; do
    if [ "$(h "$REAL/$p")" != "$(h "$SHADOW/$p")" ]; then
      echo "NOTE: $p differs between real and shadow (someone edited it): the copied dig materials were derived from the shadow's version -> prefer --regen"
    fi
  done
  ndiff=$(cd "$SHADOW/Content" && find BRTerrain -type f | while read f; do [ "$(h "$SHADOW/Content/$f")" = "$(h "$REAL/Content/$f")" ] || echo "$f"; done | wc -l)
  echo "maps to copy:${todo:- none}; BRTerrain files to copy: $ndiff"
  [ $DRY = 1 ] && { echo "(dry run)"; exit 0; }
  mkdir -p "$BK/Content/Maps"
  for p in $todo; do
    cp -p "$REAL/$p" "$BK/$p" || { echo "backup of $p failed"; exit 7; }
    cp "$SHADOW/$p" "$REAL/$p.td_tmp" && mv -f "$REAL/$p.td_tmp" "$REAL/$p" || { echo "copy of $p failed (restore from $BK)"; exit 8; }
    [ "$(h "$REAL/$p")" = "$(h "$SHADOW/$p")" ] && echo "applied $p" || { echo "VERIFY FAILED $p (backup in $BK)"; exit 9; }
  done
  if [ -d "$REAL/Content/BRTerrain" ]; then mkdir -p "$BK/Content" && cp -rp "$REAL/Content/BRTerrain" "$BK/Content/"; fi
  mkdir -p "$REAL/Content/BRTerrain"
  cp -rp "$SHADOW/Content/BRTerrain/." "$REAL/Content/BRTerrain/"
  bad=$(cd "$SHADOW/Content" && find BRTerrain -type f | while read f; do [ "$(h "$SHADOW/Content/$f")" = "$(h "$REAL/Content/$f")" ] || echo "$f"; done | wc -l)
  [ "$bad" = 0 ] || { echo "VERIFY FAILED: $bad BRTerrain files differ (backup in $BK)"; exit 10; }
  echo "copied /Game/BRTerrain ($(find "$REAL/Content/BRTerrain" -type f | wc -l) files)"
  echo "backups: $BK"
else
  [ $DRY = 1 ] && { echo "(dry run) would back up Range_Terrain.umap (+ Content/BRTerrain), then run build_content.py (td.sh gpu) on the real project"; exit 0; }
  mkdir -p "$BK/Content/Maps"
  for p in $PKGS; do cp -p "$REAL/$p" "$BK/$p" || { echo "backup of $p failed"; exit 7; }; done
  [ -d "$REAL/Content/BRTerrain" ] && cp -rp "$REAL/Content/BRTerrain" "$BK/Content/"
  export PROJ_ROOT='C:\Users\confido_employee\BallisticRangeUE'
  export TD_LOG=$BK/build_content.log
  cd "$HERE"
  ./td.sh gpu build_content.py 3600 || { echo "build_content.py failed (log $TD_LOG; backups $BK)"; exit 11; }
  grep -a "TDC " "$TD_LOG" | sed 's/^\[[^]]*\]\[[^]]*\]//' | cut -c1-300
  grep -aq "TDC saved Range_Terrain ok=True" "$TD_LOG" || { echo "Range_Terrain was NOT saved (log $TD_LOG; backups $BK)"; exit 12; }
  echo "regen done; backups: $BK"
fi
echo "NEXT: rebuild the real module (TerrainDig/** + Config/BRData/terrain.json + Materials/terrain.json are already in place), launch the game; console br.terrain.Stats must say 'content ok'."
