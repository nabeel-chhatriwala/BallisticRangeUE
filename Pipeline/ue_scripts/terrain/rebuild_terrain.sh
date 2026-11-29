#!/bin/bash
# Full rebuild of the UE terrain port (run from WSL). Steps: numpy prep -> textures/materials -> levels -> verify+stills.
#   rebuild_terrain.sh [prep] [assets] [level] [capture]     (no args = all)
set -e
export PATH=~/tools/bin:$PATH
D=/mnt/c/Users/confido_employee/ue_scripts/terrain
LOGS=${BR_TERRAIN_LOGS:-/tmp/ue_terrain_logs}; mkdir -p $LOGS
STEPS=${@:-prep assets level capture}
for s in $STEPS; do
  t0=$(date +%s)
  case $s in
    prep)    ~/ai-video/venv/bin/python -I $D/prep_terrain.py > $LOGS/prep.log 2>&1 ;;
    assets)  ue-py-gpu $D/build_terrain_assets.py 2400 > $LOGS/assets.log 2>&1 ;;
    level)   rm -f /mnt/c/Users/confido_employee/BallisticRangeUE/Content/Maps/Range_Terrain.umap /mnt/c/Users/confido_employee/BallisticRangeUE/Content/Maps/Range_Main.umap
             ue-py-gpu $D/build_terrain_level.py 3000 > $LOGS/level.log 2>&1
             # polish agent: calibrated exposure / sun / sky / fog / post look on top of the base lighting actors
             ue-py /mnt/c/Users/confido_employee/ue_scripts/polish/apply_look.py 900 >> $LOGS/level.log 2>&1 ;;
    capture) ue-py-gpu $D/capture_terrain.py 3600 > $LOGS/capture.log 2>&1 ;;
  esac
  echo "$s: $(( $(date +%s) - t0 )) s  (log $LOGS/$s.log)"
  grep -hE "TERRAIN|CAPTURE|Error:|Failed to compile" $LOGS/$s.log 2>/dev/null | grep -v "Failed to load '" | tail -25 || true
done
