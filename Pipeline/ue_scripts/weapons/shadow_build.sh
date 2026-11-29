#!/bin/bash
# Compile check of the BallisticRangeUE module WITHOUT touching the open editor's DLL: builds a "shadow" copy of the
# project (Source + Config + .uproject; Content is a junction to the real Content) in C:\Users\confido_employee\ue_shadow.
# The shadow editor binaries can also run headless python checks against the real content (shadow_py.sh).
#   ue_scripts/weapons/shadow_build.sh
set -e
SRC=/mnt/c/Users/confido_employee/BallisticRangeUE
DST=/mnt/c/Users/confido_employee/ue_shadow/BallisticRangeUE
mkdir -p "$DST"
rsync -a --delete "$SRC/Source/" "$DST/Source/"
rsync -a --delete "$SRC/Config/" "$DST/Config/"
cp "$SRC/BallisticRangeUE.uproject" "$DST/"
if [ ! -e "$DST/Content" ]; then
  cmd.exe /c mklink /J "C:\\Users\\confido_employee\\ue_shadow\\BallisticRangeUE\\Content" "C:\\Users\\confido_employee\\BallisticRangeUE\\Content" < /dev/null
fi
BAT=/mnt/c/Users/confido_employee/ue_shadow/build_shadow.bat
printf '@echo off\r\ncd /d C:\\Users\\confido_employee\\ue_shadow\\BallisticRangeUE\r\ncall "C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Build\\BatchFiles\\Build.bat" BallisticRangeUEEditor Win64 Development -Project="C:\\Users\\confido_employee\\ue_shadow\\BallisticRangeUE\\BallisticRangeUE.uproject" -WaitMutex -NoHotReloadFromIDE\r\n' > "$BAT"
cd /mnt/c/Users/confido_employee/ue_shadow
timeout 2400 cmd.exe /c build_shadow.bat < /dev/null
