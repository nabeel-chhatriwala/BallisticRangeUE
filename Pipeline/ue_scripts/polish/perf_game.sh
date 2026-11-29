#!/bin/bash
# Offscreen -game GPU timing on the SHADOW project (no window): CSV profiler, idle player at the bench, 1920x1080.
#   perf_game.sh <tag> <frames> [extra UE args, e.g. -ExecCmds="sg.ShadowQuality 4,r.X 1"]
# -> C:\Users\confido_employee\ue_shadow\BallisticRangeUE\Saved\Profiling\CSV\<newest>.csv ; summary printed by perf_csv.py
TAG=$1; N=${2:-900}; shift 2
UP='C:\Users\confido_employee\ue_shadow\BallisticRangeUE\BallisticRangeUE.uproject'
BAT=/mnt/c/Users/confido_employee/ue_shadow/perf_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -ResX=1920 -ResY=1080 -csvGpuStats -csvCaptureFrames=%s -ExitAfterCsvProfiling -csvMetadata=tag=%s %s -stdout -FullStdOutLogOutput\r\n' "$UP" "$N" "$TAG" "$*" > $BAT
cd /mnt/c/Users/confido_employee/ue_shadow
rc=0; flock -s /tmp/ue.lock timeout 1500 cmd.exe /c perf_$$.bat < /dev/null || rc=$?
rm -f $BAT; exit $rc
