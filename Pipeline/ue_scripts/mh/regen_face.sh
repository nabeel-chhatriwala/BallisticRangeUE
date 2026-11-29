#!/bin/bash
# W9 MHGEN: regenerate MetaHuman face(s) end to end (fictional: parametric MetaHuman face fitted to OUR MakeHuman head).
#   regen_face.sh <variant>...      (e.g. regen_face.sh m01h)    every step logged with timings in out/regen.log
# 1 Blender: BR head skin + neck ring + portrait + torso top     2 seam data (ring plane / profile)
# 3 similarity ICP + NRICP of the MetaHuman archetype onto the BR head (MH-topology target)
# 4 MHGen headless: create character, SetBodyJoints(BR skeleton), FitStateToTargetVertices, eyes, lashes
# 5 MHGen editor: age-matched skin detail, skin-tone calibration, grooms, cloud auto-rig, 4K texture sources, Optimized build,
#   then neck-seam trim + cleanup + inspect                       6 copy into the real Content (game off) + mh_faces.json
# 7 MHGORE converter (face materials / mh_skin.json)              8 load check in the real project (mhgen shadow)
set -u
cd /mnt/c/Users/confido_employee/ue_scripts/mh
P=~/.cache/ue_destruction/wave9/mhgen/venv/bin/python
LOG=out/regen.log
t() { echo "$(date +%T) $*" | tee -a $LOG; }
for v in "$@"; do
  T0=$(date +%s)
  t "$v 1 blender extract"; ~/tools/bin/br-blender -b --python bl_extract_head.py -- $v $PWD/src --portrait > /dev/null 2>&1
  ~/tools/bin/br-blender -b --python tools/bl_extract_torso.py -- $v $PWD/src > /dev/null 2>&1
  t "$v 2 seam data"; $P tools/seam_data.py $v >> $LOG
  W=0.85; case $v in *h) ;; *) W=0.75;; esac
  t "$v 3 icp + nricp (blend $W)"; $P tools/cmp_face.py $v A0 >> $LOG; $P tools/nricp.py $v A0 N3 $W >> $LOG
  echo "{\"variants\":[\"$v\"],\"stages\":[\"create\",\"joints\",\"fit\",\"eyes\",\"lashes\",\"dump\"],\"opts\":{\"target\":\"N3\"}}" > out/args_build.json
  t "$v 4 MHGen create/joints/fit"; ./mhgen_run.sh mh_build.py --name regen_build_$v --timeout 1800 >> $LOG 2>&1
  t "$v 5 MHGen finish (hf,eyes,calib,grooms,rig,tex,build + post + inspect)"; ./run_all.sh --stages hf,eyes,calib,grooms,rig,tex,build $v
  t "$v 6 copy + mh_faces.json"; ./copy_to_real.sh $v Common >> $LOG 2>&1
  t "$v done in $(( $(date +%s)-T0 ))s (then: python3 tools/gen_mh_faces.py <all done variants>; ~/.cache/ue_destruction/wave9/mhgore/run_convert.sh only=$v; verify_real.py on the shadow)"
done
