#!/bin/bash
# Offscreen -game GPU timing of Range_Main at 1920x1080 (player at PlayerStart_Bench looking downrange).
#   perf.sh <tag> "<extra ExecCmds, comma separated>"   -> CSV in BallisticRangeUE/Saved/Profiling/CSV, summary printed
TAG=$1; EX=$2; CX=$3
BAT=/mnt/c/Users/confido_employee/ue_cltperf_$$.bat
CMDS="r.ScreenPercentage 150,r.VSync 0,t.MaxFPS 0,r.GPUStatsEnabled 1,csv.GpuStats 1${EX:+,$EX}"
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "C:\\Users\\confido_employee\\BallisticRangeUE\\BallisticRangeUE.uproject" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -ResX=1280 -ResY=720 -csvCaptureFrames=2400 -ExitAfterCsvProfiling -csvGpuStats -csvExecCmds="%s" -ExecCmds="%s" -stdout -FullStdOutLogOutput\r\n' "$CX" "$CMDS" > $BAT
cd /mnt/c/Users/confido_employee
rc=0; flock -s /tmp/ue.lock timeout 600 cmd.exe /c ue_cltperf_$$.bat < /dev/null > ~/.cache/ue_hc_clutter/logs/perf_$TAG.log 2>&1 || rc=$?
rm -f $BAT
CSV=$(ls -t /mnt/c/Users/confido_employee/AppData/Local/UnrealEngine/5.8/Saved/Profiling/CSV/*.csv 2>/dev/null | head -1); [ -n "$CSV" ] && cp "$CSV" ~/.cache/ue_hc_clutter/perf_$TAG.csv
echo "rc=$rc csv=$CSV"
[ -n "$CSV" ] && ~/ai-video/venv/bin/python -I /mnt/c/Users/confido_employee/ue_scripts/veg2/perf_sum.py "$CSV" 600
SS=$(ls -t /mnt/c/Users/confido_employee/AppData/Local/UnrealEngine/5.8/Saved/Screenshots/*/*.png 2>/dev/null | head -1)
[ -n "$SS" ] && [ "$SS" -nt ~/.cache/ue_hc_clutter/logs/perf_$TAG.log -o -n "$SS" ] && cp "$SS" /mnt/c/Users/confido_employee/ue_shots/hc_clutter/game_$TAG.png && echo "screenshot $SS"
