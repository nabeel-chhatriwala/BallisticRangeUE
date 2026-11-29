#!/bin/bash
# LAKE: applies the lake's content changes to the REAL project (run by the lead after the user's game is closed).
#
#   apply_lake.sh            copy mode (default): the two changed maps + /Game/BRWater from the LAKE shadow
#   apply_lake.sh --dry-run  only checks / prints what it would do
#   apply_lake.sh --regen    re-run the edits on the real project instead of copying (use when a real map changed
#                            since the LAKE shadow copy was taken, i.e. copy mode refuses): carve the basin into the real
#                            landscapes, move / remove the vegetation instances, save (needs the C++ with Water/ built
#                            into the real project first: BRLakeEditorLibrary)
#
# Idempotent: a package already equal to the shadow's version is skipped. Refuses when a real package differs from both
# the hash recorded when the shadow was copied (real_hashes_t0.txt) and the shadow result, or when a UE process has the
# real project open. Every real file it replaces is first copied to C:\Users\confido_employee\ue_backups\lake_<date>\.
# The C++ (Source/BallisticRangeUE/Water/**) and Config/BRData/water.json are already in the real tree: rebuild the
# real module (ue-build) as usual; the lake itself is spawned at runtime by UBRWaterSubsystem.
set -u
REAL=/mnt/c/Users/confido_employee/BallisticRangeUE
SHADOW=/mnt/c/Users/confido_employee/ue_shadow_dest_lake/BallisticRangeUE
HERE=/mnt/c/Users/confido_employee/ue_scripts/lake
T0=$HERE/real_hashes_t0.txt
STAMP=$(date +%Y%m%d_%H%M%S)
BK=/mnt/c/Users/confido_employee/ue_backups/lake_$STAMP
MODE=copy; DRY=0
for a in "$@"; do
  case $a in --dry-run) DRY=1 ;; --regen) MODE=regen ;; *) echo "unknown arg $a"; exit 2 ;; esac
done
PKGS="Content/Maps/Range_Terrain.umap Content/Maps/Range_Veg.umap"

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
      echo "REFUSED: real $p changed since the LAKE shadow copy (real $r, recorded $t). Use --regen."; exit 6
    fi
    todo="$todo $p"
  done
  # new content folder: /Game/BRWater (whole folder from the shadow)
  ndiff=$(cd "$SHADOW/Content" && find BRWater -type f | while read f; do [ "$(h "$SHADOW/Content/$f")" = "$(h "$REAL/Content/$f")" ] || echo "$f"; done | wc -l)
  echo "maps to copy:${todo:- none}; BRWater files to copy: $ndiff"
  [ $DRY = 1 ] && { echo "(dry run)"; exit 0; }
  mkdir -p "$BK/Content/Maps"
  for p in $todo; do
    cp -p "$REAL/$p" "$BK/$p" || { echo "backup of $p failed"; exit 7; }
    cp "$SHADOW/$p" "$REAL/$p.lake_tmp" && mv -f "$REAL/$p.lake_tmp" "$REAL/$p" || { echo "copy of $p failed (restore from $BK)"; exit 8; }
    [ "$(h "$REAL/$p")" = "$(h "$SHADOW/$p")" ] && echo "applied $p" || { echo "VERIFY FAILED $p (backup in $BK)"; exit 9; }
  done
  if [ -d "$REAL/Content/BRWater" ]; then mkdir -p "$BK/Content" && cp -rp "$REAL/Content/BRWater" "$BK/Content/"; fi
  mkdir -p "$REAL/Content/BRWater"
  cp -rp "$SHADOW/Content/BRWater/." "$REAL/Content/BRWater/"
  echo "copied /Game/BRWater ($(find "$REAL/Content/BRWater" -type f | wc -l) files)"
  echo "backups: $BK"
else
  # regen: same scripts as on the shadow, against the real project (PROJ_ROOT)
  [ $DRY = 1 ] && { echo "(dry run) would run export_heights / apply_terrain / dump_region / veg_plan / veg_apply / build_content on the real project"; exit 0; }
  mkdir -p "$BK/Content/Maps"
  for p in $PKGS; do cp -p "$REAL/$p" "$BK/$p"; done
  [ -d "$REAL/Content/BRWater" ] && cp -rp "$REAL/Content/BRWater" "$BK/Content/"
  export PROJ_ROOT='C:\Users\confido_employee\BallisticRangeUE'
  cd "$HERE"
  ./lk.sh py export_heights.py 900 || exit 10
  # the carve is computed from the ORIGINAL heights (h_*_orig.r16): 0 = original (carve now), 2 = already carved, 1 = other
  ~/ai-video/venv/bin/python -I -c "
import numpy as np,sys
st=set()
for k in ('near','main'):
    a=np.fromfile('out/h_%s_final.r16'%k,'<u2'); o=np.fromfile('out/h_%s_orig.r16'%k,'<u2'); c=np.fromfile('out/h_%s_after.r16'%k,'<u2')
    st.add(0 if (a==o).all() else (2 if (a==c).all() else 1))
sys.exit(1 if 1 in st or len(st)>1 else st.pop())
"; rc=$?
  if [ $rc = 1 ]; then echo "REFUSED: real landscape heights are neither original nor carved - re-run carve.py on new exports first"; exit 11; fi
  if [ $rc = 0 ]; then
    ./lk.sh gpu apply_terrain.py 1800 || exit 12
    ./lk.sh py dump_region.py 900 || exit 13          # vegetation still original here
    ~/ai-video/venv/bin/python -I veg_plan.py || exit 14
    ./lk.sh py veg_apply.py 900 || exit 15
  else
    echo "landscape already carved: terrain + vegetation steps skipped"
  fi
  echo '{}' > out/content_opts.json
  ./lk.sh gpu build_content.py 2400 || exit 16
  echo "regen done; backups: $BK"
fi
echo "NEXT: rebuild the real module (Source/BallisticRangeUE/Water/** + Config/BRData/water.json are already in place), launch the game."
