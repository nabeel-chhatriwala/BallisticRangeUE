#!/bin/bash
# W8 FACE runner: fx.sh py|gpu <script.py> [timeout]  -> editor python on the FACE shadow through br-job (content saves:
# check `br-job status` says "user game: off" first)
MODE=$1; SCRIPT=$(wslpath -w "$(realpath "$2")"); T=${3:-1800}
D=/mnt/c/Users/confido_employee/ue_shadow_dest_face
UP='C:\Users\confido_employee\ue_shadow_dest_face\BallisticRangeUE\BallisticRangeUE.uproject'
EXE='C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
if [ $MODE = py ]; then R='-nullrhi'; KIND=headless; else R='-AllowCommandletRendering -RenderOffScreen -NoSound'; KIND=render; fi
TAG=${TAG:-last}
BAT=fx_run_$$.bat
printf '@echo off\r\n"%s" "%s" -run=pythonscript -script="%s" -unattended %s -nosplash -stdout -FullStdOutLogOutput > %s\r\n' "$EXE" "$UP" "$SCRIPT" "$R" "C:\\Users\\confido_employee\\ue_shadow_dest_face\\py_${TAG}.log 2>&1" > $D/$BAT
cd $D
ID=$(~/tools/bin/br-job submit --kind $KIND --area face -- cmd.exe /c $BAT | tail -1)
echo "job $ID"
timeout $T ~/tools/bin/br-job wait $ID | tail -2
grep -a "BRFACEIMP\|Error\|Traceback" $D/py_${TAG}.log | tail -40
rm -f $D/$BAT
