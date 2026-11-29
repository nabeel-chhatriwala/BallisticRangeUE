#!/bin/bash
# Round-2 scripted OFFSCREEN game session on the shadow project: -BRWeaponAutotest2 (bolt work, reloads, muzzle FX, brass,
# impacts) -> C:\Users\confido_employee\ue_shots\weapons2\g2_*.png.   usage: shadow_game2.sh [shadow|main] [extra args]
P=${1:-shadow}; shift || true
if [ "$P" = main ]; then UP='C:\Users\confido_employee\BallisticRangeUE\BallisticRangeUE.uproject'; else UP='C:\Users\confido_employee\ue_shadow\BallisticRangeUE\BallisticRangeUE.uproject'; fi
BAT=/mnt/c/Users/confido_employee/ue_shadow/game2_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -ResX=1600 -ResY=900 -BRWeaponAutotest2 %s -stdout -FullStdOutLogOutput\r\n' "$UP" "$*" > $BAT
cd /mnt/c/Users/confido_employee/ue_shadow
rc=0; flock -s /tmp/ue.lock timeout 900 cmd.exe /c game2_$$.bat < /dev/null || rc=$?
rm -f $BAT; exit $rc
