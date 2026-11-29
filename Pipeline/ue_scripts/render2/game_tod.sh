#!/bin/bash
# Offscreen -game session on the RENDER2 shadow: ABRTimeOfDay -BRToDShots cycles all presets, screenshots (player view with HUD,
# shed interior, towards the sun) -> C:\Users\confido_employee\ue_shots\render2\game_<preset>_<view>.png, then quits.
#   game_tod.sh [extra args]
UP='C:\Users\confido_employee\ue_shadow_render2\BallisticRangeUE\BallisticRangeUE.uproject'
BAT=/mnt/c/Users/confido_employee/ue_shadow_render2/gametod_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -ResX=1920 -ResY=1080 -BRToDShots %s -stdout -FullStdOutLogOutput\r\n' "$UP" "$*" > $BAT
cd /mnt/c/Users/confido_employee/ue_shadow_render2
rc=0; flock -s /tmp/ue.lock timeout 1200 cmd.exe /c gametod_$$.bat < /dev/null || rc=$?
rm -f $BAT; exit $rc
