#!/bin/bash
# usage: shadow_py.sh <script.py (WSL path on C:)> [timeout_s] -- ue-py-gpu on the RENDER2 shadow project (offscreen GPU, no window)
set -e
SCRIPT=$(wslpath -w "$(realpath "$1")"); T=${2:-1800}
BAT=/mnt/c/Users/confido_employee/ue_shadow_render2/run_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "C:\\Users\\confido_employee\\ue_shadow_render2\\BallisticRangeUE\\BallisticRangeUE.uproject" -run=pythonscript -script="%s" -unattended -AllowCommandletRendering -RenderOffScreen -NoSound -nosplash -stdout -FullStdOutLogOutput %s\r\n' "$SCRIPT" "$R2ARGS" > $BAT
cd /mnt/c/Users/confido_employee/ue_shadow_render2
rc=0; flock -s /tmp/ue.lock timeout $T cmd.exe /c run_$$.bat < /dev/null || rc=$?
rm -f $BAT; exit $rc
