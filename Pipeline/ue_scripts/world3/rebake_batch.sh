#!/bin/bash
# WORLD3: sequential 2x re-bakes of the BallisticRange structure assets (one Blender instance). Logs ~/.cache/ue_world3/logs/rb_<x>.log
cd /mnt/c/Users/confido_employee/BallisticRange
for spec in "$@"; do
  s=${spec%%:*}; extra=""; [ "$spec" != "$s" ] && extra=${spec#*:}
  log=~/.cache/ue_world3/logs/rb_${s%.py}${extra:+_${extra//[=,]/_}}.log
  timeout 1800 ~/tools/bin/br-blender -b --python blender/world_hero/rebake.py -- script=$s mult=2 maxres=4096 stage=noprev $extra > $log 2>&1
  echo "$s $extra rc=$? $(grep -c 'W3REBAKE DONE' $log) $(grep -E 'EXPORTED' $log | sed 's/.*glb\///' | cut -c1-80 | tr '\n' ' ')"
done
