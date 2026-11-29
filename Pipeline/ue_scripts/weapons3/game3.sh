#!/bin/bash
# Round-3 scripted OFFSCREEN game session on the shadow project: -BRWeaponAutotest3 (viewmodel lighting golden / noon /
# open / dusk, scope lens 1x-25x + sun glare, trails, steel at 300 / 1000 m, HUD + F1 page, walk bob)
#   -> C:\Users\confido_employee\ue_shots\weapons3\g3_*.png
# usage: game3.sh [shadow|main] [extra args, e.g. -BRAuto3Cmd="br.vm.Fill 2|br.scope.Decode 0"]
P=${1:-shadow}; shift || true
if [ "$P" = main ]; then UP='C:\Users\confido_employee\BallisticRangeUE\BallisticRangeUE.uproject'; else UP='C:\Users\confido_employee\ue_shadow\BallisticRangeUE\BallisticRangeUE.uproject'; fi
BAT=/mnt/c/Users/confido_employee/ue_shadow/game3_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -ResX=1600 -ResY=900 -BRWeaponAutotest3 %s -stdout -FullStdOutLogOutput\r\n' "$UP" "$*" > $BAT
cd /mnt/c/Users/confido_employee/ue_shadow
rc=0; flock -s /tmp/ue.lock timeout 1200 cmd.exe /c game3_$$.bat < /dev/null || rc=$?
rm -f $BAT; exit $rc
