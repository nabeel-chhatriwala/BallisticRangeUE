#!/bin/bash
# W9 MHCLOTH runner: cl.sh py|gpu <script.py> [timeout_s]  -> editor python on the mhcloth shadow through br-job
# py = -nullrhi headless; gpu = offscreen rendering (shader compile / thumbnails). Log: <shadow>/py_${TAG:-last}.log
MODE=$1; SCRIPT=$(wslpath -w "$(realpath "$2")"); T=${3:-1800}
D=/mnt/c/Users/confido_employee/ue_shadow_dest_mhcloth
UP='C:\Users\confido_employee\ue_shadow_dest_mhcloth\BallisticRangeUE\BallisticRangeUE.uproject'
EXE='C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
if [ "$MODE" = py ]; then R='-nullrhi'; KIND=headless; else R='-AllowCommandletRendering -RenderOffScreen -NoSound'; KIND=render; fi
BAT=cl_run_$$.bat
printf '@echo off\r\n"%s" "%s" -run=pythonscript -script="%s" -unattended %s -nosplash -stdout -FullStdOutLogOutput > %s\r\n' "$EXE" "$UP" "$SCRIPT" "$R" "C:\\Users\\confido_employee\\ue_shadow_dest_mhcloth\\py_${TAG:-last}.log 2>&1" > $D/$BAT
cd $D
ID=$(~/tools/bin/br-job submit --kind $KIND --area mhcloth --timeout $T -- cmd.exe /c $BAT | tail -1)
echo "job $ID"
~/tools/bin/br-job wait $ID | tail -2
grep -a "MHCLOTH" $D/py_${TAG:-last}.log | tail -${LINES_OUT:-60}
rm -f $D/$BAT
