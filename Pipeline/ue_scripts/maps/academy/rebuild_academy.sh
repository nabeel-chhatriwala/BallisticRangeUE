#!/bin/bash
# W14 ACADEMY: full, reproducible rebuild of Campaign_Academy (Map A "Ridgeline Training Centre") from WSL.
#   rebuild_academy.sh [fetch] [prep] [blend] [terrain] [parts] [place] [light] [capture]      (no args = all but fetch/capture)
# UE steps run through br-job (run_ue.sh: headless = ue-py, render = ue-py-gpu); logs in ~/.cache/ue_destruction/wave14/academy/logs.
# Never run while somebody else's job holds Academy maps open; the user's game is never touched.
set -e
export PATH=~/tools/bin:$PATH
D=/mnt/c/Users/confido_employee/ue_scripts/maps/academy
PY="$HOME/ai-video/venv/bin/python -I"
LOGS=~/.cache/ue_destruction/wave14/academy/logs; mkdir -p $LOGS
STEPS=${@:-prep blend terrain parts place light}
cd $D
for s in $STEPS; do
  t0=$(date +%s)
  case $s in
    fetch)   $PY fetch.py > $LOGS/fetch.log 2>&1 ;;                       # Poly Haven CC0 textures -> C:\Users\confido_employee\ue_assets_w14\academy
    prep)    $PY prep_terrain.py > $LOGS/prep.log 2>&1                    # heightfields, holes, splats, env mask
             $PY prep_veg.py >> $LOGS/prep.log 2>&1                       # vegetation scatter (data/veg) + canopy mask
             $PY gen_textures.py >> $LOGS/prep.log 2>&1 ;;                # number atlas, honour board, fictional flags, skid decal
    blend)   blender -b --factory-startup -P blender/parts.py > $LOGS/blend.log 2>&1 ;;   # range-kit parts -> data/glb/*.glb
    terrain) TO=3000 ./run_ue.sh gpu terrain build_terrain_assets.py build_levels.py ;;  # landscape materials + Academy_Terrain + persistent
    parts)   echo '{}' > data/parts_args.json
             TO=3600 ./run_ue.sh cpu parts build_parts.py ;;            # textures, MIs, part meshes (Nanite) under /Game/BRMaps/Academy
    place)   TO=3600 ./run_ue.sh cpu place build_structures.py build_campus.py build_veg.py build_clutter.py ;;
    light)   TO=2400 ./run_ue.sh gpu light build_light.py ;;              # Academy_Light_{morning,midday,dusk}
    capture) TO=3600 ./run_ue.sh gpu capture capture.py ;;                # stills (data/capture_args.json)
  esac
  echo "== $s: $(( $(date +%s) - t0 )) s"
done
