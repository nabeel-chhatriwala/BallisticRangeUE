#!/bin/bash
# Bake hero assets sequentially (one Blender at a time). usage: bake_all.sh [ar15 m82 lpvo lr] ; logs ~/.cache/ue_hero/logs/bake_<id>.log
export LD_LIBRARY_PATH=/usr/lib/wsl/lib
B=/mnt/c/Users/confido_employee/BallisticRange/blender/guns_hero
for id in ${@:-ar15 m82 lpvo lr}; do
  case $id in
    ar15) s="$B/ar15h.py --" ;;
    m82)  s="$B/m82h.py --" ;;
    lpvo) s="$B/scopeh.py -- kind=lpvo" ;;
    lr)   s="$B/scopeh.py -- kind=lr" ;;
  esac
  echo "== $id $(date +%T)"
  timeout 3600 ~/tools/bin/br-blender -b --python $s bake=1 bsamples=16 > ~/.cache/ue_hero/logs/bake_$id.log 2>&1
  grep -E "\[hero\] (set|DONE)|Traceback|Error:" ~/.cache/ue_hero/logs/bake_$id.log | grep -v HIPEW
done
echo "== all done $(date +%T)"
