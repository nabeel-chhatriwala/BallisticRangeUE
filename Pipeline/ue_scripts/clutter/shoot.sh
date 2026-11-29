#!/bin/bash
# shoot.sh <tag> [ab=1] : capture the bench views (cap_bench.json) for <tag>, retrying only the missing stills after a GPU OOM crash
TAG=$1; AB=${2:-1}; SH=/mnt/c/Users/confido_employee/ue_shots/hc_clutter
H=/mnt/c/Users/confido_employee/ue_scripts/clutter
for try in 1 2 3 4; do
  miss=$(python3 -c "
import json,os
v=json.load(open('$H/cap_bench.json'))['shots']; ab=$AB
m=[s for s in v if not os.path.exists('$SH/%s$TAG.png'%s) or (ab and not os.path.exists('$SH/%s${TAG}_off.png'%s))]
print(json.dumps(m))")
  [ "$miss" = "[]" ] && { echo "shoot $TAG complete"; exit 0; }
  echo "try $try missing $miss"
  WAITN=3 CARGS="{\"tag\":\"$TAG\",\"ab\":$([ $AB = 1 ] && echo true || echo false),\"shots\":$miss}" LOGSUF=_$TAG $H/run.sh gpu cap.py 2400 CLTCAP | grep -v "CLTCAP C:" | tail -2
done
