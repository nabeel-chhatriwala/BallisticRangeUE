#!/bin/bash
# W8 FACE: rebuild the in-game heads with ARKit + viseme morph targets and check them against the shipped heads.
#   build_faces.sh [ids...]   (h ids -> build_variant.py / ue_assets_human2; plain ids -> build_variant_v1.py / ue_assets_human)
cd /mnt/c/Users/confido_employee/ue_scripts/human3
L=~/.cache/ue_destruction/wave8/face
IDS=${@:-m01h f01h f03h m04h m02 f02 m03}
for v in $IDS; do
  case $v in *h) S=build_variant.py; R=/mnt/c/Users/confido_employee/ue_assets_human2 ;; *) S=build_variant_v1.py; R=/mnt/c/Users/confido_employee/ue_assets_human ;; esac
  ~/tools/bin/br-blender -b --python $S -- $v > $L/bl_$v.log 2>&1
  ~/tools/bin/br-blender -b --python cmp_heads.py -- $R/$v/BRH_${v}_head.fbx /mnt/c/Users/confido_employee/ue_assets_human3/$v/BRH_${v}_head.fbx 2>&1 | grep CMP > $L/cmp_$v.txt
  echo "$v tracebacks=$(grep -c Traceback $L/bl_$v.log) $(grep -o 'max position diff.*' $L/cmp_$v.txt) $(grep -o 'keys [0-9]* [0-9]*' $L/cmp_$v.txt)"
done
