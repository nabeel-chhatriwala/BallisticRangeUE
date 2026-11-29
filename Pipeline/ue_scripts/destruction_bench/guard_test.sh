#!/bin/bash
# Commit-guard check (agent QA, LEAD 11-28): headless (-nullrhi, t.MaxFPS 120: no GPU load next to the user's game) -game run
# of a shadow, governor automatic from Cinematic, driven through the live inbox. br.perf.FakeFreeCommitGB fakes free commit:
#   A 2 GB  (< panic 3): "commit panic" -> straight to the Medium floor bundle, budget capped at 0.5
#   B 5 GB  (< min 6)  : panic holds (no recovery, no step up)
#   C 8 GB             : "commit recovered" after panicRecoverS, then the cheap tracks climb back (10 s each)
#   D 5 GB             : with the tracks at the top, "BRPERF up blocked: free commit 5.0 GB" - the costly bundle stays down
#   E 8 GB             : costly groups back, but only >= costlyMinGapS after the last change
# Output: <out>/guard.log, <out>/guard_steps.txt. Stops only its own process.   guard_test.sh <tag> [--project <WSL dir>]
set -u
TAG=${1:?tag}; shift
P=/mnt/c/Users/confido_employee/ue_shadow_dest_qa/BallisticRangeUE
while [ $# -gt 0 ]; do case "$1" in --project) P=$2; shift 2;; *) shift;; esac; done
PW=$(echo "$P" | sed -E 's#^/mnt/([a-z])/#\U\1:/#' | tr '/' '\\')
OUT=/mnt/c/Users/confido_employee/ue_shots/destruction/gov/$TAG; OUTW="C:/Users/confido_employee/ue_shots/destruction/gov/$TAG"
mkdir -p "$OUT"; rm -f "$P/Saved/BRLive/inbox.txt"
STEPS=$OUT/guard_steps.txt; : > $STEPS
BAT=/mnt/c/Users/confido_employee/guard_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s\\BallisticRangeUE.uproject" /Game/Maps/Range_Main -game -nullrhi -unattended -nosound -nosplash -Multiprocess -DisablePython -BRPerfLog -guardtest_%s -abslog=%s/guard.log\r\n' "$PW" "$TAG" "$OUTW" > $BAT
cd /mnt/c/Users/confido_employee
~/.cache/ue_destruction/heavy.sh 1200 cmd.exe /c $(basename $BAT) > $OUT/heavy.out 2>&1 &
HPID=$!
mypid() { powershell.exe -NoProfile -c "Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%'\" | Where-Object { \$_.CommandLine -like '*guardtest_$TAG*' } | ForEach-Object { \$_.ProcessId }" 2>/dev/null | tr -d '\r' | head -1; }
live() { echo "[$(date +%T)] > $*" >> $STEPS; ~/tools/bin/br-live --project "$P" "$@" >> $STEPS 2>&1; }
for i in $(seq 1 240); do grep -aq "BRPERF start" $OUT/guard.log 2>/dev/null && break; sleep 5; done
grep -aq "BRPERF start" $OUT/guard.log || { echo "no BRPERF start line"; kill $HPID 2>/dev/null; exit 1; }
live "t.MaxFPS 120"; sleep 30
live "br.perf.FakeFreeCommitGB 2"; sleep 15; live "br.perf.status"
live "br.perf.FakeFreeCommitGB 5"; sleep 25; live "br.perf.status"
live "br.perf.FakeFreeCommitGB 8"; sleep 100; live "br.perf.status"
live "br.perf.FakeFreeCommitGB 5"; sleep 45; live "br.perf.status"
live "br.perf.FakeFreeCommitGB 8"; sleep 50; live "br.perf.status"
PID=$(mypid); echo "stopping our game pid $PID" >> $STEPS
[ -n "$PID" ] && powershell.exe -NoProfile -c "Stop-Process -Id $PID -Force" 2>/dev/null
wait $HPID 2>/dev/null; rm -f $BAT
echo "== governor lines"; grep -a "BRPERF level\|BRPERF up blocked\|FakeFreeCommitGB = " $OUT/guard.log | sed -E 's/^\[[^]]*\]\[[^]]*\]//' | cut -c1-300
