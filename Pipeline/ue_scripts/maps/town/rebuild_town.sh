#!/bin/bash
# W14 TOWN: rebuild Map B "Vellmont" (/Game/Maps/Campaign/Town/Campaign_Town) from scratch.
#   rebuild_town.sh            full rebuild (prep -> textures/materials -> landscape + levels -> everything placed)
#   rebuild_town.sh place      re-run placement only (e.g. after "W14 KIT PUBLISHED" real modules): structures,
#                              clutter, veg, light, dress
#   rebuild_town.sh shots      stills (capture_args.json / capture_views.json) + contact sheets
# Every editor run goes through br-job (run_ue.sh). Logs: ~/.cache/ue_destruction/wave14/town/logs/.
set -e
D=/mnt/c/Users/confido_employee/ue_scripts/maps/town
cd $D
PY=~/ai-video/venv/bin/python
mode=${1:-full}
if [ $mode = full ]; then
  $PY -I prep_town.py                       # heights, splats, texture slices (numpy / PIL)
  $PY -I make_posters.py                    # fictional printed matter
  rm -f data/skip_tex.flag
  ./run_ue.sh gpu build_assets.py assets 2400          # texture arrays + landscape / dig-patch materials
  ./run_ue.sh gpu build_levels.py levels 2400          # persistent map, 8 sublevels, landscape, post T0
  echo '["build_mats.py"]' > data/steps.json
  ./run_ue.sh cpu run_steps.py mats 1800
fi
if [ $mode = full ] || [ $mode = place ]; then
  echo '["build_structures.py", "build_clutter.py", "build_veg.py", "build_light.py", "build_dress.py", "verify_corridors.py"]' > data/steps.json
  ./run_ue.sh cpu run_steps.py place 3600
fi
if [ $mode = full ] || [ $mode = shots ]; then
  ./shots.sh
fi
