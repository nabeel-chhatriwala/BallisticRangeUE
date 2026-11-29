#!/bin/bash
# Governor end-to-end check (agent QA): an offscreen -game run of a shadow driven through the live inbox (br-live):
#   1) synthetic game-thread load (br.perf.SimGameMs 45): the cpu track steps first, then the gpu track (split <= 1), then the
#      destruction budget at the Medium floor; never below Medium.     2) load off: steps back up (budget first) after 10 s each.
#   3) synthetic GPU load (br.perf.SimGpuMs 40): the gpu track steps first.  4) manual "sg.ShadowQuality 2": paused, value kept.
#   5) br.perf.enable 1: resumed.  6) "scalability 2": honoured (the engine alone would ignore it) + paused.  7) br.perf.force 1/0.
# Output: <out>/gov.log (game log), <out>/gov_steps.txt (our commands + replies). Stops only its own process.
#   gov_test.sh <tag> [--project <WSL project dir>] [--quick]
set -u
TAG=${1:?tag}; shift
P=/mnt/c/Users/confido_employee/ue_shadow_dest_qa/BallisticRangeUE
QUICK=0
while [ $# -gt 0 ]; do case "$1" in --project) P=$2; shift 2;; --quick) QUICK=1; shift;; *) shift;; esac; done
PW=$(echo "$P" | sed -E 's#^/mnt/([a-z])/#\U\1:/#' | tr '/' '\\')
OUT=/mnt/c/Users/confido_employee/ue_shots/destruction/gov/$TAG; OUTW="C:/Users/confido_employee/ue_shots/destruction/gov/$TAG"
mkdir -p "$OUT"; rm -f "$P/Saved/BRLive/inbox.txt"
STEPS=$OUT/gov_steps.txt; : > $STEPS
BAT=/mnt/c/Users/confido_employee/gov_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s\\BallisticRangeUE.uproject" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -Multiprocess -ResX=960 -ResY=540 -BRPerfLog -govtest_%s -abslog=%s/gov.log\r\n' "$PW" "$TAG" "$OUTW" > $BAT
cd /mnt/c/Users/confido_employee
~/.cache/ue_destruction/heavy.sh 1500 cmd.exe /c $(basename $BAT) > $OUT/heavy.out 2>&1 &
HPID=$!
mypid() { powershell.exe -NoProfile -c "Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%'\" | Where-Object { \$_.CommandLine -like '*govtest_$TAG*' } | ForEach-Object { \$_.ProcessId }" 2>/dev/null | tr -d '\r' | head -1; }
live() { echo "[$(date +%T)] > $*" >> $STEPS; ~/tools/bin/br-live --project "$P" "$@" >> $STEPS 2>&1; }
status() { live "br.perf.status"; grep -a "BRPERF level\|BRPERF s \|paused\|honoured\|resumed\|floor" $OUT/gov.log 2>/dev/null | tail -3 >> $STEPS; }
# wait for the world (the governor's start line) - heavy.sh may wait for memory first
for i in $(seq 1 240); do grep -aq "BRPERF start" $OUT/gov.log 2>/dev/null && break; sleep 5; done
grep -aq "BRPERF start" $OUT/gov.log || { echo "no BRPERF start line"; kill $HPID 2>/dev/null; exit 1; }
sleep 25   # warm-up (8 s) + streaming
status
H=${QUICK}
live "br.perf.SimGameMs 45"; sleep $([ $H = 1 ] && echo 25 || echo 45); status
live "br.perf.SimGameMs 0"; sleep $([ $H = 1 ] && echo 30 || echo 130); status
live "br.perf.SimGpuMs 40"; sleep 20; status
live "br.perf.SimGpuMs 0"; sleep 3
live "sg.ShadowQuality 2"; sleep 3; status
live "br.perf.enable 1"; sleep 3; status
live "scalability 2"; sleep 3; status
live "br.perf.force 1"; sleep 3; status
live "br.perf.force 0"; sleep 2; status
PID=$(mypid); echo "stopping our game pid $PID" >> $STEPS
[ -n "$PID" ] && powershell.exe -NoProfile -c "Stop-Process -Id $PID -Force" 2>/dev/null
wait $HPID 2>/dev/null; rm -f $BAT
echo "== level changes"; grep -a "BRPERF level\|BRPERF manual\|paused\|resumed\|floor\|forced\|automatic" $OUT/gov.log | sed -E 's/^\[[^]]*\]\[[^]]*\]//' | cut -c1-230
