#!/bin/bash
# HC-VIEWMODEL agent compile check / runner on a PRIVATE shadow copy (C:\Users\confido_employee\ue_shadow_vm; Content = junction
# to the real Content). Never rm -rf inside it (junction!) -- remove with `cmd /c rmdir`.
#   shadow.sh build          : rsync Source/Config/.uproject + compile BallisticRangeUEEditor
#   shadow.sh py <script.py> : headless python (offscreen rendering) on the shadow binaries
set -e
SRC=/mnt/c/Users/confido_employee/BallisticRangeUE
SH=/mnt/c/Users/confido_employee/ue_shadow_vm
DST=$SH/BallisticRangeUE
WDST='C:\Users\confido_employee\ue_shadow_vm\BallisticRangeUE'
case $1 in
  build)
    mkdir -p "$DST"
    rsync -a --delete "$SRC/Source/" "$DST/Source/"
    rsync -a --delete "$SRC/Config/" "$DST/Config/"
    cp "$SRC/BallisticRangeUE.uproject" "$DST/"
    if [ ! -e "$DST/Content" ]; then
      cmd.exe /c mklink /J "$WDST\\Content" "C:\\Users\\confido_employee\\BallisticRangeUE\\Content" < /dev/null
    fi
    printf '@echo off\r\ncd /d %s\r\ncall "C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Build\\BatchFiles\\Build.bat" BallisticRangeUEEditor Win64 Development -Project="%s\\BallisticRangeUE.uproject" -WaitMutex -NoHotReloadFromIDE\r\n' "$WDST" "$WDST" > $SH/build.bat
    cd $SH; timeout 3000 cmd.exe /c build.bat < /dev/null ;;
  py)
    SCRIPT=$(wslpath -w "$(realpath "$2")"); T=${3:-1800}
    printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "%s\\BallisticRangeUE.uproject" -run=pythonscript -script="%s" -unattended -AllowCommandletRendering -RenderOffScreen -NoSound -nosplash -stdout -FullStdOutLogOutput %s\r\n' "$WDST" "$SCRIPT" "$4" > $SH/run_$$.bat
    cd $SH; rc=0; flock -s /tmp/ue.lock timeout $T cmd.exe /c run_$$.bat < /dev/null || rc=$?
    rm -f $SH/run_$$.bat; exit $rc ;;
  game)
    # shadow.sh game <tag> [extra args] : offscreen -game session (-BRWeaponAutotest3; add -BRAuto3Suite=vm), shots -> ue_shots/hc_viewmodel/g_<tag>_*.png
    TAG=$2; shift 2
    OUTW='C:/Users/confido_employee/ue_shots/hc_viewmodel'; mkdir -p /mnt/c/Users/confido_employee/ue_shots/hc_viewmodel
    printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s\\BallisticRangeUE.uproject" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -ResX=1600 -ResY=900 -BRWeaponAutotest3 -BRAuto3Out=%s/g_%s_ %s -stdout -FullStdOutLogOutput\r\n' "$WDST" "$OUTW" "$TAG" "$*" > $SH/game_$$.bat
    cd $SH; rc=0; flock -s /tmp/ue.lock timeout 1500 cmd.exe /c game_$$.bat < /dev/null > $HOME/.cache/ue_hc_viewmodel/logs/game_$TAG.log 2>&1 || rc=$?
    rm -f $SH/game_$$.bat; exit $rc ;;
esac
