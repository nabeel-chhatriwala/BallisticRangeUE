#!/bin/bash
# Tail-trigger check (agent QA): headless (-nullrhi) -game run of a shadow driven through the live inbox (br-live), like gov_test.sh.
#   1) synthetic tail: br.perf.SimSpikeMs 70 every 50 frames (2 % of frames 70 ms, p90 untouched) at the Medium level:
#      expect "down (destruction budget): tail: ..." about every tail.windowS (1 -> 0.75 -> 0.5 -> 0.35 -> 0.25), then
#      "costly groups to the floor", and NO track steps (p90 is fine).
#   2) spikes off: no step up for tail.upWindowS (hysteresis), then budget back up first.
# Output: <out>/tail.log (game log), <out>/tail_steps.txt. Stops only its own process.
#   tail_test.sh <tag> [--project <WSL project dir>]
set -u
TAG=${1:?tag}; shift
P=/mnt/c/Users/confido_employee/ue_shadow_dest_qa/BallisticRangeUE
while [ $# -gt 0 ]; do case "$1" in --project) P=$2; shift 2;; *) shift;; esac; done
PW=$(echo "$P" | sed -E 's#^/mnt/([a-z])/#\U\1:/#' | tr '/' '\\')
OUT=/mnt/c/Users/confido_employee/ue_shots/destruction/gov/$TAG; OUTW="C:/Users/confido_employee/ue_shots/destruction/gov/$TAG"
mkdir -p "$OUT"; rm -f "$P/Saved/BRLive/inbox.txt"
STEPS=$OUT/tail_steps.txt; : > $STEPS
BAT=/mnt/c/Users/confido_employee/tail_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s\\BallisticRangeUE.uproject" /Game/Maps/Range_Main -game -nullrhi -unattended -nosound -nosplash -Multiprocess -DisablePython -ResX=960 -ResY=540 -BRPerfLog -BRPerfMax=1 -tailtest_%s -abslog=%s/tail.log\r\n' "$PW" "$TAG" "$OUTW" > $BAT
cd /mnt/c/Users/confido_employee
~/.cache/ue_destruction/heavy.sh 1200 cmd.exe /c $(basename $BAT) > $OUT/heavy.out 2>&1 &
HPID=$!
mypid() { powershell.exe -NoProfile -c "Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%'\" | Where-Object { \$_.CommandLine -like '*tailtest_$TAG*' } | ForEach-Object { \$_.ProcessId }" 2>/dev/null | tr -d '\r' | head -1; }
live() { echo "[$(date +%T)] > $*" >> $STEPS; ~/tools/bin/br-live --project "$P" "$@" >> $STEPS 2>&1; }
status() { live "br.perf.status"; grep -a "BRPERF level\|tail" $OUT/tail.log 2>/dev/null | tail -2 >> $STEPS; }
for i in $(seq 1 240); do grep -aq "BRPERF start" $OUT/tail.log 2>/dev/null && break; sleep 5; done
grep -aq "BRPERF start" $OUT/tail.log || { echo "no BRPERF start line"; kill $HPID 2>/dev/null; exit 1; }
sleep 25
# -BRPerfMax=1: automatic, capped at Medium (like the F1 Medium case), so only the budget / tail path can act.
# -nullrhi + t.MaxFPS 120 (60 paces 16.7 / 33.3 ms frames: p90 30 ms, no recovery possible): frame times are the game thread's alone (no GPU contention with the user's game; the tail logic
# only uses frame times), a steady 16.7 ms base with the synthetic spikes on top.
live "t.MaxFPS 120"; sleep 12
status
live "br.perf.SimSpikeEvery 50"; live "br.perf.SimSpikeMs 70"; sleep 70; status
live "br.perf.SimSpikeMs 0"; sleep 110; status
PID=$(mypid); echo "stopping our game pid $PID" >> $STEPS
[ -n "$PID" ] && powershell.exe -NoProfile -c "Stop-Process -Id $PID -Force" 2>/dev/null
wait $HPID 2>/dev/null; rm -f $BAT
echo "== level / budget changes"; grep -a "BRPERF level\|BRPERF tail\|BRPERF config: tail\|floor" $OUT/tail.log | sed -E 's/^\[[^]]*\]\[[^]]*\]//' | cut -c1-260
