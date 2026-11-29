#!/bin/bash
# Rebuild the range content port (structures + vegetation sublevels) from the Godot project.
#   ./rebuild_range.sh [dump] [prep] [materials] [import] [structures] [veg] [sublevels] [capture]   (no args = all but capture)
# dump: headless Godot (br-godot-lin, read-only) -> dump/ ; prep: numpy -> ue/ + tex/ ; the rest are UE commandlet runs.
set -e
export PATH=~/tools/bin:$PATH
H=/mnt/c/Users/confido_employee/ue_scripts/range
PY=~/ai-video/venv/bin/python
steps="$*"; [ -z "$steps" ] && steps="dump prep materials import structures veg sublevels"
for s in $steps; do
  echo "== $s"
  case $s in
    dump) (cd /mnt/c/Users/confido_employee && timeout 900 br-godot-lin --script $H/godot/dump_range.gd | grep -a "DUMP") ;;
    prep) $PY -I $H/convert.py && $PY -I $H/prep_veg.py && $PY -I $H/gen_textures.py ;;
    materials) ue-py-gpu $H/build_materials.py 1500 | grep -a "BRMAT" ;;
    import) ue-py $H/import_dump.py 1500 | grep -a "BRIMP.*glb\|BRIMP DONE" ;;
    structures) ue-py $H/build_structures.py 1500 | grep -a "BRSTRUCT \(stats\|saved\|verify\|WARN\)" ;;
    veg) ue-py $H/build_veg.py 3000 | grep -a "BRVEG \(total\|saved\|WARN\)" ;;
    sublevels) ue-py $H/add_sublevels.py 600 | grep -a "BRSUB" ;;
    capture) ue-py-gpu $H/capture_range.py 2400 | grep -a "BRCAP" ;;
  esac
done
