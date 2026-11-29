#!/bin/bash
# W2 VFX content build (headless, -nullrhi) on the VFX shadow project. usage: [BRV_ONLY=mesh,tex,mat] run_build.sh
D=/mnt/c/Users/confido_employee/ue_scripts/destruction_vfx
BAT=/mnt/c/Users/confido_employee/vfx_build_$$.bat
printf '@echo off\r\nset BRV_ONLY=%s\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "C:\\Users\\confido_employee\\ue_shadow_dest_vfx\\BallisticRangeUE\\BallisticRangeUE.uproject" -run=pythonscript -script="C:\\Users\\confido_employee\\ue_scripts\\destruction_vfx\\build_vfx_content.py" -unattended -nullrhi -nosplash -stdout -FullStdOutLogOutput\r\n' "$BRV_ONLY" > $BAT
cd /mnt/c/Users/confido_employee
~/.cache/ue_destruction/heavy.sh 1800 cmd.exe /c vfx_build_$$.bat > $D/build.log 2>&1 &
HP=$!
# the editor's startup UBT ValidatePlatforms (machine-wide Build.bat lock) starves behind other agents' builds: hold the build queue
until grep -q "LogInit" $D/build.log 2>/dev/null || ! kill -0 $HP 2>/dev/null; do sleep 2; done
timeout 300 flock /tmp/ue_dest_build.lock bash -c "until grep -q 'AutoSDK ReturnCode' $D/build.log || ! kill -0 $HP 2>/dev/null; do sleep 1; done"
wait $HP; rc=$?
rm -f $BAT
grep -E "BRV |Error|Traceback|error:" $D/build.log | grep -v "LogLinker\|Error: 0\|LogPython: Error: 0" | head -40
echo rc=$rc
