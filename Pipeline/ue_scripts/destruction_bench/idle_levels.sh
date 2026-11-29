#!/bin/bash
# Idle steady-state p90 per quality level + commit residue of floor <-> Cinematic round trips (agent QA, LEAD 11-28; QUIET WINDOW only).
# Plain game (no bench harness): offscreen 1920x1080, -DisablePython, player at spawn looking downrange, no input. Driven by the live
# inbox; the governor's br.perf.log 1 prints "BRPERF s ... frame p50 X p90 Y | p90 game R render G gpu B" every second.
#   1) levels: br.perf.force 1 / 2 / 3 / 4, each 15 s settle + 20 s measured
#   2) at Cinematic (4): A/Bs, each 10 s settle + 20 s: GDF off (r.AOGlobalDistanceField 0), Lumen GI off (r.Lumen.DiffuseIndirect.Allow 0),
#      VSM off (r.Shadow.Virtual.Enable 0) - each restored after
#   3) round trips: force 1 -> 4 -> 1 three times, 20 s each; "BRPERF level ... commit proc" lines give the residue per trip
# Env: MIMALLOC=0 (default) or MIMALLOC=purge (sets MIMALLOC_PURGE_DELAY=0 for the game process).
#   idle_levels.sh <tag> [--purge] [--post-timing]   (--post-timing: board line "QA Q4 TIMING DONE" right after the A/Bs)
set -u
TAG=${1:?tag}; shift
PURGE=0; POSTT=0
for a in "$@"; do case "$a" in --purge) PURGE=1;; --post-timing) POSTT=1;; esac; done
P=/mnt/c/Users/confido_employee/ue_shadow_dest_qa/BallisticRangeUE
PW=$(echo "$P" | sed -E 's#^/mnt/([a-z])/#\U\1:/#' | tr '/' '\\')
OUT=/mnt/c/Users/confido_employee/ue_shots/destruction/gov/$TAG; OUTW="C:/Users/confido_employee/ue_shots/destruction/gov/$TAG"
mkdir -p "$OUT"; rm -f "$P/Saved/BRLive/inbox.txt"
STEPS=$OUT/steps.txt; : > $STEPS
BAT=/mnt/c/Users/confido_employee/idle_$$.bat
ENVLINE=""; [ $PURGE = 1 ] && ENVLINE='set MIMALLOC_PURGE_DELAY=0\r\n'
printf "@echo off\r\n${ENVLINE}\"C:\\\\Program Files\\\\Epic Games\\\\UE_5.8\\\\Engine\\\\Binaries\\\\Win64\\\\UnrealEditor.exe\" \"%s\\\\BallisticRangeUE.uproject\" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -Multiprocess -DisablePython -ResX=1920 -ResY=1080 -BRPerfLog -idletest_%s -abslog=%s/idle.log\r\n" "$PW" "$TAG" "$OUTW" > $BAT
cd /mnt/c/Users/confido_employee
~/.cache/ue_destruction/heavy.sh 1500 cmd.exe /c $(basename $BAT) > $OUT/heavy.out 2>&1 &
HPID=$!
mypid() { powershell.exe -NoProfile -c "Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%'\" | Where-Object { \$_.CommandLine -like '*idletest_$TAG*' } | ForEach-Object { \$_.ProcessId }" 2>/dev/null | tr -d '\r' | head -1; }
# segment marks: a harmless cvar of the governor set to 101, 102, ... (the game logs 'br.perf.SimSpikeEvery = "N"'; SimSpikeMs stays 0)
MARKN=100; MARKS=$OUT/marks.txt; : > $MARKS
mark() { MARKN=$((MARKN + 1)); echo "$MARKN $*" >> $MARKS; echo "[$(date +%T)] MARK $MARKN $*" >> $STEPS; ~/tools/bin/br-live --project "$P" "br.perf.SimSpikeEvery $MARKN" >> $STEPS 2>&1; }
live() { echo "[$(date +%T)] > $*" >> $STEPS; ~/tools/bin/br-live --project "$P" "$@" >> $STEPS 2>&1; }
summary() {
python3 - "$OUT/idle.log" "$MARKS" > "$1" <<'EOF'
import re, sys, statistics
log = open(sys.argv[1], errors="replace").read().splitlines()
names = dict(l.split(" ", 1) for l in open(sys.argv[2]).read().splitlines() if " " in l)
# segments: from each "QAMARK <name>" echo in the game log to the next one; p90s from the per-second "BRPERF s" lines
segs = []; cur = None
for l in log:
    m = re.search(r'br\.perf\.SimSpikeEvery = "(\d+)"', l)
    if m and m.group(1) in names:
        cur = [names[m.group(1)], []]; segs.append(cur); continue
    m = re.search(r"BRPERF s .*frame p50 ([\d.]+) p90 ([\d.]+) \| p90 game ([\d.]+) render ([\d.]+) gpu ([\d.]+)", l)
    if m and cur:
        cur[1].append(tuple(float(x) for x in m.groups()))
print("segment              n  frame p50  frame p90  game p90  render p90  gpu p90   (median of the per-second 2 s windows)")
for name, v in segs:
    if not v or name.startswith("-"): continue
    med = lambda i: statistics.median(x[i] for x in v)
    print("%-18s %3d  %8.1f  %8.1f  %8.1f  %9.1f  %7.1f" % (name, len(v), med(0), med(1), med(2), med(3), med(4)))
print()
print("commit at each level change (round trips):")
for l in log:
    m = re.search(r"BRPERF level gpu (\d) cpu (\d) \((\w+)\).*commit proc ([\d.]+) GB, free ([\d.-]+) GB \| (.{0,40})", l)
    if m:
        print("  %-9s commit %5s GB free %5s GB | %s" % (m.group(3), m.group(4), m.group(5), m.group(6)))
EOF
}
for i in $(seq 1 240); do grep -aq "BRPERF start" $OUT/idle.log 2>/dev/null && break; sleep 5; done
grep -aq "BRPERF start" $OUT/idle.log || { echo "no BRPERF start line"; kill $HPID 2>/dev/null; exit 1; }
sleep 30
for L in 1 2 3 4; do live "br.perf.force $L"; sleep 15; mark "level$L"; sleep 20; mark "-"; done
live "br.perf.force 4"; sleep 5
for AB in "r.AOGlobalDistanceField 0|r.AOGlobalDistanceField 1|gdf_off" "r.Lumen.DiffuseIndirect.Allow 0|r.Lumen.DiffuseIndirect.Allow 1|lumen_off" "r.Shadow.Virtual.Enable 0|r.Shadow.Virtual.Enable 1|vsm_off"; do
  ON=${AB%%|*}; REST=${AB#*|}; OFF=${REST%%|*}; NAME=${REST#*|}
  live "$ON"; sleep 10; mark "ab_$NAME"; sleep 20; mark "-"; live "$OFF"; sleep 10; mark "ab_${NAME}_restored"; sleep 10; mark "-"
done
if [ $POSTT = 1 ]; then
  summary $OUT/timing_summary.txt
  { echo "[$(date '+%Y-%m-%d %H:%M')] W3 QA -> LEAD + COVERAGE: QA Q4 TIMING DONE - the GPU is yours (heavy.sh 2 slots); my round trips / MIMALLOC A/B / 30 min soak now share the machine. Idle p90 per level + Cinematic A/Bs (spawn view, 1080p offscreen, median of 2 s p90 windows):"
    grep -aE "^(segment|level|ab_)" $OUT/timing_summary.txt | sed 's/^/  /'; } >> ~/.cache/ue_destruction/BOARD.md
fi
for K in 1 2 3; do live "br.perf.force 1"; sleep 20; mark "trip${K}_floor"; live "br.perf.force 4"; sleep 20; mark "trip${K}_cine"; done
live "br.perf.force 1"; sleep 20; mark "end_floor"
PID=$(mypid); echo "stopping our game pid $PID" >> $STEPS
[ -n "$PID" ] && powershell.exe -NoProfile -c "Stop-Process -Id $PID -Force" 2>/dev/null
wait $HPID 2>/dev/null; rm -f $BAT
summary $OUT/idle_summary.txt
cat $OUT/idle_summary.txt
