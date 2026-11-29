#!/bin/bash
# iter.sh <tag> '<layers json list>' ['<knobs json>'] : rebuild Range_Clutter (nullrhi, CPU) then shoot the bench views (GPU, A/B, retries)
TAG=$1; LAY=$2; KN=${3:-{\}}
H=/mnt/c/Users/confido_employee/ue_scripts/clutter
for try in 1 2 3; do
  WAITN=3 CARGS="{\"layers\":$LAY,\"knobs\":$KN,\"shoot\":false}" $H/run.sh cpu build_clutter.py 3000 "CLT " | grep -a "CLT stats\|CLT instances\|CLT decals\|CLT saved\|Error" | grep -v "HttpListener\|CLTM" | cut -c1-600
  grep -aq "CLT saved .* ok=True" ~/.cache/ue_hc_clutter/logs/build_clutter.log && break
  echo "build try $try failed"
done
grep -aq "CLT saved .* ok=True" ~/.cache/ue_hc_clutter/logs/build_clutter.log || { echo "BUILD FAILED"; exit 1; }
cp $H/last_build.json ~/.cache/ue_hc_clutter/build$TAG.json
$H/shoot.sh $TAG
