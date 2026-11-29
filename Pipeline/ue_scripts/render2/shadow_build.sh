#!/bin/bash
# RENDER2 compile check: builds the module in a private shadow copy C:\Users\confido_employee\ue_shadow_render2 (Source +
# Config + .uproject copied, Content = junction to the real Content) so the open editor/game DLL is untouched.
#   ue_scripts/render2/shadow_build.sh            NEVER rm -rf inside the shadow (Content junction!) -- use `cmd /c rmdir`.
# Config: real Config is copied, then ue_scripts/render2/shadow_overlay/*.ini (if any) is appended per file (experiments).
set -e
H=/mnt/c/Users/confido_employee/ue_scripts/render2
SRC=/mnt/c/Users/confido_employee/BallisticRangeUE
DST=/mnt/c/Users/confido_employee/ue_shadow_render2/BallisticRangeUE

mkdir -p "$DST"
EXC=""; [ -f $H/shadow_exclude.txt ] && EXC="--exclude-from=$H/shadow_exclude.txt"   # other agents' WIP files that do not compile yet
rsync -a --delete --delete-excluded $EXC "$SRC/Source/" "$DST/Source/"
# Weapon/** is mid-edit by the weapons agent: use their last shadow-compiled copy (ue_shadow) unless R2_REAL_WEAPON=1
if [ -n "$EXC" ] && [ -z "$R2_REAL_WEAPON" ]; then rsync -a --delete /mnt/c/Users/confido_employee/ue_shadow/BallisticRangeUE/Source/BallisticRangeUE/Weapon/ "$DST/Source/BallisticRangeUE/Weapon/"; else rsync -a --delete "$SRC/Source/BallisticRangeUE/Weapon/" "$DST/Source/BallisticRangeUE/Weapon/"; fi
rsync -a --delete "$SRC/Config/" "$DST/Config/"
for f in $H/shadow_overlay/*.ini; do [ -e "$f" ] && { printf '\r\n' >> "$DST/Config/$(basename $f)"; cat "$f" >> "$DST/Config/$(basename $f)"; echo "overlay $(basename $f)"; }; done
cp "$SRC/BallisticRangeUE.uproject" "$DST/"
if [ ! -e "$DST/Content" ]; then
  cmd.exe /c mklink /J "C:\\Users\\confido_employee\\ue_shadow_render2\\BallisticRangeUE\\Content" "C:\\Users\\confido_employee\\BallisticRangeUE\\Content" < /dev/null
fi
[ "$1" = noconfig_build ] && exit 0
BAT=/mnt/c/Users/confido_employee/ue_shadow_render2/build_shadow.bat
printf '@echo off\r\ncd /d C:\\Users\\confido_employee\\ue_shadow_render2\\BallisticRangeUE\r\ncall "C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Build\\BatchFiles\\Build.bat" BallisticRangeUEEditor Win64 Development -Project="C:\\Users\\confido_employee\\ue_shadow_render2\\BallisticRangeUE\\BallisticRangeUE.uproject" -WaitMutex -NoHotReloadFromIDE\r\n' > "$BAT"
cd /mnt/c/Users/confido_employee/ue_shadow_render2
timeout 2400 cmd.exe /c build_shadow.bat < /dev/null
