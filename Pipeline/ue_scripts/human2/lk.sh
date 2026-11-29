#!/bin/bash
# LOOK runner: lk.sh py|gpu <script.py> [timeout]  -> editor python on the LOOK shadow through br-job
MODE=$1; SCRIPT=$(wslpath -w "$(realpath "$2")"); T=${3:-1500}
D=/mnt/c/Users/confido_employee/ue_shadow_dest_look
UP='C:\Users\confido_employee\ue_shadow_dest_look\BallisticRangeUE\BallisticRangeUE.uproject'
EXE='C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
if [ $MODE = py ]; then R='-nullrhi'; KIND=headless; else R='-AllowCommandletRendering -RenderOffScreen -NoSound'; KIND=render; fi
BAT=lk_run_$$.bat
printf '@echo off\r\n"%s" "%s" -run=pythonscript -script="%s" -unattended %s -nosplash -stdout -FullStdOutLogOutput > %s\r\n' "$EXE" "$UP" "$SCRIPT" "$R" "C:\\Users\\confido_employee\\ue_shadow_dest_look\\py_${TAG:-last}.log 2>&1" > $D/$BAT
cd $D
ID=$(~/tools/bin/br-job submit --kind $KIND --area look -- cmd.exe /c $BAT | tail -1)
echo $ID
~/tools/bin/br-job wait $ID | tail -2
tail -c 300 $D/py_${TAG:-last}.log | tail -3
rm -f $D/$BAT
