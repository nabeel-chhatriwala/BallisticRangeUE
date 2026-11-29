#!/bin/bash
# game_shots.sh <tag> -- REAL in-game verification (offscreen -game on the real project, no window): ABRTimeOfDay -BRToDShots
# cycles all 7 presets (player view with viewmodel + HUD, shed interior, towards the sun) -> ue_shots/render2/game_*.png,
# copied to ue_shots/hc_grade/game_<tag>/. Uses the SAVED level (run `ue-py ue_scripts/polish/apply_look.py` first).
TAG=${1:-now}
UP='C:\Users\confido_employee\BallisticRangeUE\BallisticRangeUE.uproject'
BAT=/mnt/c/Users/confido_employee/hcgame_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -ResX=1920 -ResY=1080 -BRToDShots -stdout -FullStdOutLogOutput\r\n' "$UP" > $BAT
bash /mnt/c/Users/confido_employee/ue_scripts/weapons3/waitmem.sh 8 || true
cd /mnt/c/Users/confido_employee
T0=$(date +%s)
rc=0; flock -s /tmp/ue.lock timeout 1500 cmd.exe /c hcgame_$$.bat < /dev/null > /mnt/c/Users/confido_employee/ue_scripts/hillclimb/_args/game_$$.log 2>&1 || rc=$?
rm -f $BAT
D=/mnt/c/Users/confido_employee/ue_shots/hc_grade/game_$TAG; mkdir -p $D
for f in /mnt/c/Users/confido_employee/ue_shots/render2/game_*.png; do
  [ $(stat -c %Y "$f") -ge $T0 ] && cp "$f" $D/
done
ls $D | wc -l; echo "rc=$rc -> $D"
