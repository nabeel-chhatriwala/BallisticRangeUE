#!/bin/bash
# Offscreen -game GPU timing on the RENDER2 shadow project (no window): CSV profiler, idle player at the bench, 1920x1080.
#   perf_game.sh <tag> <frames> [extra UE args, e.g. -ExecCmds="r.X 1"]   -> summary: python3 perf_csv.py 1
TAG=$1; N=${2:-900}; shift 2
UP='C:\Users\confido_employee\ue_shadow_render2\BallisticRangeUE\BallisticRangeUE.uproject'
BAT=/mnt/c/Users/confido_employee/ue_shadow_render2/perf_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -ResX=1920 -ResY=1080 -csvGpuStats -csvCaptureFrames=%s -ExitAfterCsvProfiling -csvMetadata=tag=%s %s -stdout -FullStdOutLogOutput\r\n' "$UP" "$N" "$TAG" "$*" > $BAT
cd /mnt/c/Users/confido_employee/ue_shadow_render2
rc=0; flock -s /tmp/ue.lock timeout ${R2TIMEOUT:-1500} cmd.exe /c perf_$$.bat < /dev/null || rc=$?
rm -f $BAT; exit $rc
