#!/bin/bash
# bench.sh -- HC bench: render the 8 standard shots (ue_scripts/hillclimb/shots.json) at 1920x1080 with the CORRECT capture
# (BRLookDevLibrary::CaptureViewEx mode 1) and the game's ToD presets, then score them against the CoD reference ranges.
#
#   bench.sh <tag> [options]                    render the CURRENT project state (look_params.json as is) -> ue_shots/hc_grade/<tag>/
#   bench.sh <variants.json> [options]          several trial variants in ONE UE launch (see bench.py header for the format)
# options:
#   --shots a_bench_gold,e_ground               subset of shots          --frames N    warm-up frames (default 48)
#   --log AGENT "what changed"                  append scores to ue_scripts/hillclimb/results.csv (one row per variant)
#   --out C:/Users/.../dir                      output root (default C:/Users/confido_employee/ue_shots/hc_grade)
#   --project shadow_dir                        run on a shadow project (e.g. C:\Users\confido_employee\ue_shadow_render2) instead of the real one
# After the run:  hc.py score <dir>   hc.py gaps <dir>   hc.py sheet out.jpg <dirA> <dirB>   (python: ~/ai-video/venv/bin/python -I)
# Runs one UE process (offscreen GPU, no window); waits for >= 8 GB free Windows commit first. ~6-10 min for 8 shots.
set -e
HC=/mnt/c/Users/confido_employee/ue_scripts/hillclimb
PY="$HOME/ai-video/venv/bin/python -I"
ARG1=$1; shift
SHOTS=null; FRAMES=48; AGENT=""; CHANGE=""; OUT="C:/Users/confido_employee/ue_shots/hc_grade"
PROJ='C:\Users\confido_employee\BallisticRangeUE\BallisticRangeUE.uproject'
while [ $# -gt 0 ]; do
  case $1 in
    --shots) SHOTS="\"$2\""; shift 2;;
    --frames) FRAMES=$2; shift 2;;
    --log) AGENT=$2; CHANGE=$3; shift 3;;
    --out) OUT=$2; shift 2;;
    --project) PROJ="$2\\BallisticRangeUE\\BallisticRangeUE.uproject"; shift 2;;
    *) echo "unknown option $1"; exit 2;;
  esac
done
ID=$$_$(date +%s)
mkdir -p $HC/_args
if [[ "$ARG1" == *.json ]]; then VARS=$(cat "$ARG1"); else VARS="[{\"tag\": \"$ARG1\"}]"; fi
$PY - "$HC/_args/$ID.json" "$SHOTS" "$FRAMES" "$OUT" <<EOF
import json, sys
v = json.loads('''$VARS''')
shots = json.loads(sys.argv[2]); shots = shots.split(',') if shots else None
json.dump({"variants": v, "shots": shots, "frames": int(sys.argv[3]), "out": sys.argv[4], "res": [1920, 1080]}, open(sys.argv[1], "w"), indent=1)
EOF
printf "ARGS = 'C:/Users/confido_employee/ue_scripts/hillclimb/_args/%s.json'\nexec(open('C:/Users/confido_employee/ue_scripts/hillclimb/bench.py').read())\n" $ID > $HC/_args/run_$ID.py
bash /mnt/c/Users/confido_employee/ue_scripts/weapons3/waitmem.sh 8 || true
SCRIPT=$(wslpath -w $HC/_args/run_$ID.py)
BAT=/mnt/c/Users/confido_employee/hcbench_$ID.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "%s" -run=pythonscript -script="%s" -unattended -AllowCommandletRendering -RenderOffScreen -NoSound -nosplash -stdout -FullStdOutLogOutput\r\n' "$PROJ" "$SCRIPT" > $BAT
cd /mnt/c/Users/confido_employee
LOG=$HC/_args/log_$ID.txt
rc=0; flock -s /tmp/ue.lock timeout ${HCTIMEOUT:-3600} cmd.exe /c hcbench_$ID.bat < /dev/null > $LOG 2>&1 || rc=$?
rm -f $BAT
grep -E "HCB|Error.*Python|Traceback|LogPython: Error" $LOG | tail -40
grep -q HCB_DONE $LOG || { echo "bench FAILED (rc=$rc), log $LOG"; exit 1; }
OUTW=$(wslpath -u "$OUT")
for T in $($PY -c "import json,sys; print(' '.join(v['tag'] for v in json.load(open(sys.argv[1]))['variants']))" $HC/_args/$ID.json); do
  echo "== $T"
  if [ -n "$AGENT" ]; then $PY $HC/hc.py score "$OUTW/$T" --log "$AGENT" "$CHANGE [$T]"; else $PY $HC/hc.py score "$OUTW/$T"; fi
done
rm -f $HC/_args/run_$ID.py
