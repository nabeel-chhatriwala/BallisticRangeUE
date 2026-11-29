#!/bin/bash
# build_all.sh [ids...] : Blender build + cap textures for each variant
cd /mnt/c/Users/confido_employee/ue_scripts/human2
IDS=${@:-m01h f01h m02h f02h m03h f03h m04h}
for v in $IDS; do
  ~/tools/bin/br-blender -b --python build_variant.py -- $v > ~/.cache/ue_destruction/wave5/look/bl_$v.log 2>&1
  python3 compose_hair.py $v >> ~/.cache/ue_destruction/wave5/look/bl_$v.log 2>&1
  python3 gen_caps.py $v >> ~/.cache/ue_destruction/wave5/look/bl_$v.log 2>&1
  echo "$v done $(grep -c Traceback ~/.cache/ue_destruction/wave5/look/bl_$v.log)"
done
