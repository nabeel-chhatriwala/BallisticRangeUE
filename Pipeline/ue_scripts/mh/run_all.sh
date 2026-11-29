#!/bin/bash
# W9 MHGEN: finish variants end to end, one editor run per variant: eyes+lashes, skin calibration, grooms, cloud rig,
# 4K texture sources, Optimized/High build; then post (trim + cleanup), inspect, copy to the real Content, mh_faces.json.
#   run_all.sh [--stages "eyes,calib,grooms,rig,tex,build"] v1 v2 ...
cd /mnt/c/Users/confido_employee/ue_scripts/mh
STAGES="eyes,calib,grooms,rig,tex,build"
if [ "$1" = "--stages" ]; then STAGES=$2; shift 2; fi
LOG=out/run_all.log
for v in "$@"; do
  t0=$(date +%s)
  st=$(python3 -c "import sys,json; print(json.dumps(sys.argv[1].split(',')))" "$STAGES")
  echo "{\"variants\":[\"$v\"],\"stages\":$st,\"opts\":{\"pipeline\":\"OPTIMIZED\",\"quality\":\"HIGH\",\"rig\":\"JOINTS_AND_BLEND_SHAPES\"},\"timeout_s\":3000}" > out/args_face.json
  ./mhgen_run.sh face_job.py --editor --name face_$v --timeout 3300 >> $LOG 2>&1
  cp out/face_$v.txt out/face_${v}_$(date +%H%M).txt 2>/dev/null
  echo "{\"variants\":[\"$v\"],\"force\":true}" > out/args_post.json
  ./mhgen_run.sh post_face.py --name post_$v --timeout 1200 >> $LOG 2>&1
  echo "{\"variant\":\"$v\",\"trim_test\":false}" > out/args_inspect.json
  ./mhgen_run.sh inspect_face.py --name inspect_$v --timeout 1200 >> $LOG 2>&1
  echo "$(date +%T) $v done in $(( $(date +%s)-t0 ))s" >> $LOG
done
