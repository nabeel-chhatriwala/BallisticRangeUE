#!/bin/bash
# W2 VFX scripted offscreen run on the VFX shadow: run_scene.sh <tag> <scene,...> [Noon,Goldenhour,Overcast] [extra args]
TAG=${1:?tag}; SCN=${2:?scenes}; TODS=${3:-Noon}; shift 3; EXTRA="$*"
D=/mnt/c/Users/confido_employee/ue_scripts/destruction_vfx
P=/mnt/c/Users/confido_employee/ue_shadow_dest_vfx/BallisticRangeUE
OUT=/mnt/c/Users/confido_employee/ue_shots/vfx/$TAG
rm -rf "$OUT"; mkdir -p "$OUT"
S=$(python3 $D/scene.py script $TAG $SCN $TODS)
LOG=vfx_$TAG.log
cd /mnt/c/Users/confido_employee/ue_shadow_dest_vfx
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "C:\\Users\\confido_employee\\ue_shadow_dest_vfx\\BallisticRangeUE\\BallisticRangeUE.uproject" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -NoSound -nosplash -windowed -ResX=1280 -ResY=720 -log=%s -BRScript=%s %s\r\n' "$LOG" "$S" "$EXTRA" > run_vfx_scene.bat
t0=$(date +%s)
rm -f $P/Saved/Logs/$LOG
~/.cache/ue_destruction/heavy.sh ${SCENE_TIMEOUT:-900} cmd.exe /c run_vfx_scene.bat > $OUT/heavy.out 2>&1 &
HP=$!
# the editor's startup UBT -Mode=ValidatePlatforms (Build.bat, machine-wide lock) starves while other agents build back to back:
# hold the shared build queue (flock) from game start until that check returned, so it gets the next Build.bat slot
until [ -f $P/Saved/Logs/$LOG ] || ! kill -0 $HP 2>/dev/null; do sleep 2; done
timeout 300 flock /tmp/ue_dest_build.lock bash -c "until grep -q 'AutoSDK ReturnCode' $P/Saved/Logs/$LOG 2>/dev/null || ! kill -0 $HP 2>/dev/null; do sleep 1; done"
wait $HP; rc=$?
# heavy.sh's timeout does not stop the Windows process: stop mine by PID
for pid in $(powershell.exe -NoProfile -c "(Get-CimInstance Win32_Process -Filter \"Name='UnrealEditor.exe'\" | Where-Object { \$_.CommandLine -like '*ue_shadow_dest_vfx*' }).ProcessId" | tr -d '\r'); do taskkill.exe /PID $pid /T /F; done
cp $P/Saved/Logs/$LOG $OUT/run.log 2>/dev/null
echo "rc=$rc wall $(( $(date +%s) - t0 )) s, $(ls $OUT/*.png 2>/dev/null | wc -l) stills"
grep -aE "BRVFX|BRDESTFX|Fatal|Ensure|Assertion|Error: .*(BRV|BRFx|BRDest)" $OUT/run.log | sed 's/^\[[^]]*\]\[[^]]*\]//' | cut -c1-300 | head -40
~/ai-video/venv/bin/python -I $D/scene.py sheet $TAG
