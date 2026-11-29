#!/bin/bash
# FXTEST content import (headless, nullrhi) on the FXTEST shadow project: textures / decal material / MIs / sound waves into
# /Game/BRDestruction/{FX,Audio} (new folders only). usage: [BRD_ONLY=tex,mat,audio] run_import.sh
D=/mnt/c/Users/confido_employee/ue_scripts/destruction_fxtest
BAT=/mnt/c/Users/confido_employee/fxtest_imp_$$.bat
printf '@echo off\r\nset BRD_ONLY=%s\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "C:\\Users\\confido_employee\\ue_shadow_dest_fxtest\\BallisticRangeUE\\BallisticRangeUE.uproject" -run=pythonscript -script="C:\\Users\\confido_employee\\ue_scripts\\destruction_fxtest\\import_content.py" -unattended -nullrhi -nosplash -stdout -FullStdOutLogOutput\r\n' "$BRD_ONLY" > $BAT
cd /mnt/c/Users/confido_employee
~/.cache/ue_destruction/heavy.sh 1800 cmd.exe /c fxtest_imp_$$.bat > $D/import.log 2>&1; rc=$?
rm -f $BAT
grep -E "BRD import|Error|Traceback" $D/import.log | grep -v "LogLinker\|Error: 0" | head -30
echo rc=$rc
