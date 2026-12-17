#!/bin/bash
# W14 TOWN: build steps + stills in ONE gpu editor session (one br-job queue wait), then contact sheets.
#   chain.sh <tag> <step.py> [step.py ...]      e.g. chain.sh _v3 build_mats.py build_light.py
D=/mnt/c/Users/confido_employee/ue_scripts/maps/town
TAG=$1; shift
RES=${RES:-1600,900}; VIEWS=${VIEWS:-all}
SH=~/.cache/ue_destruction/wave14/town/shots; OUT=/mnt/c/Users/confido_employee/ue_shots/w14town
python3 - "$TAG" "$RES" "$VIEWS" > $D/data/capture_args.json <<'PY'
import json, sys
tag, res, views = sys.argv[1], [int(v) for v in sys.argv[2].split(',')], sys.argv[3]
v = 'all' if views == 'all' else views.split(',')
print(json.dumps([{"light": "day", "dress": ["fair"], "views": v, "res": res, "frames": 64, "tag": tag},
                  {"light": "night", "dress": ["curfew"], "views": v, "res": res, "frames": 96, "tag": tag}]))
PY
python3 -c "import json,sys; print(json.dumps(sys.argv[1:] + ['capture_town.py']))" "$@" > $D/data/steps.json
cat $D/data/steps.json
TAILN=${TAILN:-60} $D/run_ue.sh gpu run_steps.py chain$TAG 5400 || exit 1
for L in day night; do
  ls $OUT/${L}_*${TAG}.png > /dev/null 2>&1 || continue
  ~/.cache/ue_destruction/wave9/mhgen/venv/bin/python ~/.cache/ue_destruction/wave9/lead/sheet.py $SH/sheet_${L}${TAG}.jpg 3 2400 $(ls $OUT/${L}_*${TAG}.png)
  cp $OUT/${L}_*${TAG}.png $SH/ 2>/dev/null || true
done
ls -la $SH | tail -3
