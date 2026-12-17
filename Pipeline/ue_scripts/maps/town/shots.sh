#!/bin/bash
# W14 TOWN: stills of every preset (day+fair, night+curfew, day bare) and contact sheets in wave14/town/shots/
D=/mnt/c/Users/confido_employee/ue_scripts/maps/town
TAG=${1:-_v2}; RES=${RES:-1600,900}; VIEWS=${VIEWS:-all}
SH=~/.cache/ue_destruction/wave14/town/shots; mkdir -p $SH
OUT=/mnt/c/Users/confido_employee/ue_shots/w14town
python3 - "$TAG" "$RES" "$VIEWS" > $D/data/capture_args.json <<'PY'
import json, sys
tag, res, views = sys.argv[1], [int(v) for v in sys.argv[2].split(',')], sys.argv[3]
v = 'all' if views == 'all' else views.split(',')
print(json.dumps([{"light": "day", "dress": ["fair"], "views": v, "res": res, "frames": 64, "tag": tag},
                  {"light": "night", "dress": ["curfew"], "views": v, "res": res, "frames": 96, "tag": tag}]))
PY
$D/run_ue.sh gpu capture_town.py cap 3000
for L in day night; do
  ls $OUT/${L}_*${TAG}.png > /dev/null 2>&1 || continue
  ~/.cache/ue_destruction/wave9/mhgen/venv/bin/python ~/.cache/ue_destruction/wave9/lead/sheet.py $SH/sheet_${L}${TAG}.jpg 3 2400 $(ls $OUT/${L}_*${TAG}.png)
  cp $OUT/${L}_*${TAG}.png $SH/ 2>/dev/null || true
done
ls -la $SH | tail -5
