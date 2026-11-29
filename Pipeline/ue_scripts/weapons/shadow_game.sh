#!/bin/bash
# Scripted OFFSCREEN game session of the shadow project (no window: -RenderOffScreen): ABRWeaponCharacter -BRWeaponAutotest
# aims / ADS / fires / scopes / reloads and writes screenshots (with HUD) to C:\Users\confido_employee\ue_shots\weapons\game_*.png
#   ue_scripts/weapons/shadow_game.sh [project: shadow|main]
P=${1:-shadow}
if [ "$P" = main ]; then UP='C:\Users\confido_employee\BallisticRangeUE\BallisticRangeUE.uproject'; else UP='C:\Users\confido_employee\ue_shadow\BallisticRangeUE\BallisticRangeUE.uproject'; fi
BAT=/mnt/c/Users/confido_employee/ue_shadow/game_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -ResX=1600 -ResY=900 -BRWeaponAutotest -stdout -FullStdOutLogOutput\r\n' "$UP" > $BAT
cd /mnt/c/Users/confido_employee/ue_shadow
rc=0; flock -s /tmp/ue.lock timeout 900 cmd.exe /c game_$$.bat < /dev/null || rc=$?
rm -f $BAT; exit $rc
