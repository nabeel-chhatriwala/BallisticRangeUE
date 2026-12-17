#!/bin/bash
# W14 LAKE: rebuild Map C "Elstrand Lake" (/Game/Maps/Campaign/Lake/Campaign_Lake + sublevels) from scratch.
#   rebuild_lake.sh [--no-prep] [--no-blender] [--ue-steps "build_lake_assets.py,..."]
# 1 prep (numpy, WSL): terrain heights / splats (prep_lake.py), architecture + placement spec (structs.py), vegetation (prep_veg.py)
# 2 Blender: architecture pieces (arch/lake_arch.py) and props (blender/gen_props.py, W14 LAKE helper)
# 3 UE, ONE editor session through br-job (run_steps.py): terrain assets + material, levels + landscapes + post,
#   light preset, materials + meshes + structures + clutter, vegetation.
# Never run while another UE process holds these packages open (save error 32); br-job queues it.
set -e
HERE=/mnt/c/Users/confido_employee/ue_scripts/maps/lake
PY=~/ai-video/venv/bin/python
LOG=~/.cache/ue_destruction/wave14/lake/logs
mkdir -p "$LOG" "$HERE/out"
PREP=1; BL=1; UE_STEPS="build_lake_assets.py,build_lake_level.py,build_lake_light.py,build_lake_props.py,build_lake_veg.py"
while [ $# -gt 0 ]; do
  case "$1" in
    --no-prep) PREP=0;; --no-blender) BL=0;; --ue-steps) UE_STEPS="$2"; shift;;
    *) echo "unknown option $1" >&2; exit 2;;
  esac; shift
done
cd "$HERE"
if [ $PREP = 1 ]; then
  $PY -I prep_lake.py | tail -3
  $PY -I structs.py
  $PY -I prep_veg.py
fi
if [ $BL = 1 ]; then
  ~/tools/bin/blender -b --factory-startup --python arch/lake_arch.py -- out/structs.json /mnt/c/Users/confido_employee/ue_assets_w14/lake/arch 2>&1 | grep LAKE_ARCH
  if [ -f blender/gen_props.py ]; then
    ~/tools/bin/blender -b --factory-startup --python blender/gen_props.py -- --no-preview 2>&1 | tail -3
  fi
  $PY -I tools/make_flags.py /mnt/c/Users/confido_employee/ue_assets_w14/lake/tex
fi
echo "terrain,empties,persist" > out/level_steps.txt
echo "mats,meshes,structures,clutter" > out/props_steps.txt
echo "$UE_STEPS" > out/run_steps.txt
~/tools/bin/br-job run --kind render --area lake --name lake_rebuild -- ~/tools/bin/ue-py-gpu run_steps.py 3600 > "$LOG/rebuild.log" 2>&1
grep -E "LAKE_RUN|LAKE_.*DONE|Error|Traceback" "$LOG/rebuild.log" | grep -v "LoadErrors\|Failed to load '" | tail -30
grep -q LAKE_RUN_ALL_DONE "$LOG/rebuild.log" && echo "REBUILD OK" || { echo "REBUILD FAILED (see $LOG/rebuild.log)"; exit 1; }
