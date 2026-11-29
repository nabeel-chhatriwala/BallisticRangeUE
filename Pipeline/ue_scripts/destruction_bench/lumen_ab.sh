#!/bin/bash
# Lumen switch A/B (agent QA, LEAD 11-28): post-switch transient + steady cost + fixed-camera stills per scalability level,
# for three Lumen surface-cache variants. Plain game (no bench harness): offscreen 1920x1080, -DisablePython, player at spawn
# looking downrange, no input, levels forced with br.perf.force through the live inbox.
#   variant cur : the current ini (engine GI@2 = AtlasSize 3584 / TraceMeshSDFs 0, GI@3 + GI@Cine = 4096 / 1)
#   variant a   : GI@2 raised to the Epic values (4096 / 1)          -> identical at High / Epic / Cinematic
#   variant b   : GI@3 + GI@Cine lowered to the High values (3584 / 0) -> identical at High / Epic / Cinematic
# The variant goes into the SHADOW's Config/DefaultScalability.ini only (copied from the real one + the variant sections), and the
# shadow copy is restored as soon as the game has read it (and again on exit). The real ini is never written.
# Sequence (2 passes, so the first entry in a fresh process and a later re-entry are both measured):
#   floor (1) settle; per pass: floor 20 s; then High (2), Epic (3), Cinematic (4): each one CSV capture of 90 s that starts on the
#   switch frame, then the Lumen cvars are printed and a HighResShot still is taken; then back to floor (1) for 60 s (captured).
# Output: ue_shots/destruction/gov/LAB_<tag>/ : game.log, steps.txt, segs.txt (segment -> CSV), shots/*.png, lab.txt (lab_stats.py)
#   lumen_ab.sh <tag> <cur|a|b>      (runs as br-job kind perf = GPU/CPU exclusive; waits for admission)
set -u
TAG=${1:?tag}; VAR=${2:?variant cur|a|b}
case "$VAR" in cur|a|b) ;; *) echo "variant must be cur, a or b"; exit 2;; esac
P=/mnt/c/Users/confido_employee/ue_shadow_dest_qa/BallisticRangeUE
REAL_INI=/mnt/c/Users/confido_employee/BallisticRangeUE/Config/DefaultScalability.ini
SH_INI=$P/Config/DefaultScalability.ini
PW=$(echo "$P" | sed -E 's#^/mnt/([a-z])/#\U\1:/#' | tr '/' '\\')
OUT=/mnt/c/Users/confido_employee/ue_shots/destruction/gov/LAB_$TAG; OUTW="C:/Users/confido_employee/ue_shots/destruction/gov/LAB_$TAG"
CSVD=$P/Saved/Profiling/CSV
[ -n "$(/mnt/c/Users/confido_employee/ue_scripts/destruction_bench/user_game.sh)" ] && { echo "user's game is running - not starting"; exit 5; }
mkdir -p "$OUT/shots" "$CSVD"; rm -f "$P/Saved/BRLive/inbox.txt" "$OUT/game.log" "$OUT"/shots/*.png "$CSVD"/lab_${TAG}_*.csv
STEPS=$OUT/steps.txt; : > $STEPS; SEGS=$OUT/segs.txt; : > $SEGS
restore_ini() { cp "$REAL_INI" "$SH_INI"; }
trap restore_ini EXIT
restore_ini
case "$VAR" in
  a) printf '\n; QA Lumen A/B variant a (shadow only)\n[GlobalIlluminationQuality@2]\nr.LumenScene.SurfaceCache.AtlasSize=4096\nr.Lumen.TraceMeshSDFs.Allow=1\n' >> "$SH_INI";;
  b) printf '\n; QA Lumen A/B variant b (shadow only)\n[GlobalIlluminationQuality@3]\nr.LumenScene.SurfaceCache.AtlasSize=3584\nr.Lumen.TraceMeshSDFs.Allow=0\n\n[GlobalIlluminationQuality@Cine]\nr.LumenScene.SurfaceCache.AtlasSize=3584\nr.Lumen.TraceMeshSDFs.Allow=0\n' >> "$SH_INI";;
esac
echo "[$(date +%T)] variant $VAR; shadow ini tail:" >> $STEPS; tail -n 9 "$SH_INI" >> $STEPS
BAT=/mnt/c/Users/confido_employee/lumenab_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s\\BallisticRangeUE.uproject" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -Multiprocess -DisablePython -ResX=1920 -ResY=1080 -ini:Engine:[SystemSettings]:r.setres=1920x1080w -BRPerfLog -csvGpuStats -lumenab_%s -abslog=%s/game.log\r\n' "$PW" "$TAG" "$OUTW" > $BAT
cd /mnt/c/Users/confido_employee
BR_JOB_KIND=perf BR_JOB_NAME=qa_lumen_$TAG ~/.cache/ue_destruction/heavy.sh 3600 cmd.exe /c $(basename $BAT) > $OUT/heavy.out 2>&1 &
HPID=$!
mypid() { powershell.exe -NoProfile -c "Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%'\" | Where-Object { \$_.CommandLine -like '*lumenab_$TAG*' } | ForEach-Object { \$_.ProcessId }" 2>/dev/null | tr -d '\r' | head -1; }
live() { echo "[$(date +%T)] > $*" >> $STEPS; ~/tools/bin/br-live --project "$P" "$@" >> $STEPS 2>&1; }
stopgame() { local PID; PID=$(mypid); echo "[$(date +%T)] stopping our game pid ${PID:-none}" >> $STEPS
  [ -n "$PID" ] && powershell.exe -NoProfile -c "Stop-Process -Id $PID -Force" 2>/dev/null; wait $HPID 2>/dev/null; rm -f $BAT; }
UG=/mnt/c/Users/confido_employee/ue_scripts/destruction_bench/user_game.sh
# the user's game (or anything on the real project) opened: GPU timing is invalid and we must not run beside it -> stop ours, rc 5
guard() { local U; U=$($UG | head -1); [ -z "$U" ] && return 0
  echo "[$(date +%T)] ABORT: UnrealEditor $U on the real project (user's game) - stopping our run" | tee -a $STEPS; stopgame; exit 5; }
# sleep in 15 s steps with the guard in between (stops us within ~15 s of the user's game appearing)
gsleep() { local left=$1; while [ $left -gt 0 ]; do local st=$(( left < 15 ? left : 15 )); sleep $st; left=$((left - st)); guard; done; }
NSEG=0
# seg <name> <level|-> <seconds>: one CSV capture that starts with the (optional) level switch
seg() {
  local NAME=$1 L=$2 S=$3 F="lab_${TAG}_$1.csv"
  guard
  NSEG=$((NSEG + 1))
  if [ "$L" = "-" ]; then live "csvprofile startfile=$F" "csvprofile start"; else live "csvprofile startfile=$F" "csvprofile start" "br.perf.force $L"; fi
  gsleep "$S"; live "csvprofile stop"
  for i in $(seq 1 60); do [ "$(grep -ac 'Capture Ended. Writing CSV' $OUT/game.log)" -ge $NSEG ] && break; sleep 0.5; done
  sleep 1; echo "$NAME $L $CSVD/$F" >> $SEGS
}
cvars() { live "sg.GlobalIlluminationQuality" "r.LumenScene.SurfaceCache.AtlasSize" "r.Lumen.TraceMeshSDFs.Allow" "r.LumenScene.SurfaceCache.CardMinResolution"; }
# admission (perf: exclusive machine) can take a while: wait while our job runner lives
for i in $(seq 1 1440); do grep -aq "BRPERF start" $OUT/game.log 2>/dev/null && break; kill -0 $HPID 2>/dev/null || break; sleep 5; done
guard
grep -aq "BRPERF start" $OUT/game.log 2>/dev/null || { echo "no BRPERF start line"; cat $OUT/heavy.out; stopgame; exit 1; }
echo "[$(date +%T)] BRPERF start seen; restoring the shadow ini (the game has read it)" >> $STEPS; restore_ini
# 1080p for real: -RenderOffScreen ignores -ResX/-ResY and renders at the engine default r.setres 1280x720 (BaseWindowsEngine.ini);
# the -ini override above + r.setres at runtime, then a check still: anything but 1920x1080 -> stop (rc 7) instead of 16 min at 720p
gsleep 5; live "HighResShot 1 filename=$OUTW/shots/res_ini.png"; sleep 6   # with the -ini override only (tells whether bench.sh's fix is enough)
echo "[$(date +%T)] render size with the -ini override only: $(python3 -c "from PIL import Image; import sys; print('%dx%d' % Image.open(sys.argv[1]).size)" "$OUT/shots/res_ini.png" 2>/dev/null)" >> $STEPS
live "r.setres 1920x1080w"; gsleep 15
live "HighResShot 1 filename=$OUTW/shots/res_check.png"; sleep 6
RES=$(python3 -c "from PIL import Image; import sys; print('%dx%d' % Image.open(sys.argv[1]).size)" "$OUT/shots/res_check.png" 2>/dev/null)
echo "[$(date +%T)] render size check: ${RES:-no still}" >> $STEPS
[ "$RES" = "1920x1080" ] || { echo "render size ${RES:-unknown}, not 1920x1080 - stopping"; stopgame; exit 7; }
gsleep 15
live "br.perf.force 1"; gsleep 45; cvars
for PASS in 1 2; do
  seg "p${PASS}_floor" - 20
  for L in 2 3 4; do
    seg "p${PASS}_L$L" $L 90
    cvars; sleep 1
    live "HighResShot 1 filename=$OUTW/shots/p${PASS}_L$L.png"; sleep 5
  done
  seg "p${PASS}_back1" 1 60
done
grep -a "BRPERF level" $OUT/game.log | sed -E 's/^\[[^]]*\]\[[^]]*\]LogBRPerf: Display: //' >> $STEPS
stopgame
python3 /mnt/c/Users/confido_employee/ue_scripts/destruction_bench/lab_stats.py "$OUT" > "$OUT/lab.txt" 2>&1
cat "$OUT/lab.txt"
