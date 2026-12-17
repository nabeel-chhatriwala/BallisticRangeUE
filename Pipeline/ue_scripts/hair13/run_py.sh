#!/bin/bash
# usage: run_py.sh <script.py (C: path, WSL form)> -> headless UnrealEditor-Cmd python on the hair shadow
S=$(wslpath -w "$(realpath "$1")")
BAT=/mnt/c/Users/confido_employee/ue_scripts/hair13/run_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "C:\\Users\\confido_employee\\ue_shadow_dest_hair\\BallisticRangeUE\\BallisticRangeUE.uproject" -run=pythonscript -script="%s" -unattended -nullrhi -nosplash -stdout -FullStdOutLogOutput\r\n' "$S" > $BAT
cd /mnt/c/Users/confido_employee/ue_scripts/hair13
cmd.exe /c run_$$.bat < /dev/null; rc=$?
rm -f $BAT; exit $rc
