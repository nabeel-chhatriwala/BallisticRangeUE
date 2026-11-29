#!/bin/bash
# usage: shadow_py.sh <script.py (WSL path on C:)> [timeout_s] -- like ue-py-gpu but runs the SHADOW project
# (C:\Users\confido_employee\ue_shadow\BallisticRangeUE: freshly built module, Content = junction to the real Content).
set -e
SCRIPT=$(wslpath -w "$(realpath "$1")"); T=${2:-1800}
BAT=/mnt/c/Users/confido_employee/ue_shadow/run_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "C:\\Users\\confido_employee\\ue_shadow\\BallisticRangeUE\\BallisticRangeUE.uproject" -run=pythonscript -script="%s" -unattended -AllowCommandletRendering -RenderOffScreen -NoSound -nosplash -stdout -FullStdOutLogOutput\r\n' "$SCRIPT" > $BAT
cd /mnt/c/Users/confido_employee/ue_shadow
rc=0; flock -s /tmp/ue.lock timeout $T cmd.exe /c run_$$.bat < /dev/null || rc=$?
rm -f $BAT; exit $rc
