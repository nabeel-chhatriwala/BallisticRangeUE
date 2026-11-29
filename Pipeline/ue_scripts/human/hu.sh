#!/bin/bash
# HUMANASSET runner (shadow project only). usage:
#   hu.sh py  <script.py> [timeout_s]        headless editor python (-nullrhi)
#   hu.sh gpu <script.py> [timeout_s]        editor python with GPU, offscreen (shader compiles, thumbnails)
#   hu.sh game <timeout_s> [map] [extra args...]   offscreen -game (default map /Game/Maps/Range_Main)
# Every launch goes through ~/.cache/ue_destruction/heavy.sh (2 slots, waits for >= 8 GB free) with -Multiprocess.
set -e
MODE=$1; shift
ROOTW=${PROJ_ROOT:-'C:\Users\confido_employee\ue_shadow_dest_humanasset\BallisticRangeUE'}
UPROJ="$ROOTW\\BallisticRangeUE.uproject"
EXE='C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
GEXE='C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe'
D=/mnt/c/Users/confido_employee/ue_shadow_dest_humanasset
BAT=hu_run_$$.bat
case $MODE in
  py|gpu)
    SCRIPT=$(wslpath -w "$(realpath "$1")"); T=${2:-1200}
    if [ $MODE = py ]; then R='-nullrhi'; else R='-AllowCommandletRendering -RenderOffScreen -NoSound'; fi
    printf '@echo off\r\n"%s" "%s" -run=pythonscript -script="%s" -unattended %s -nosplash -Multiprocess -stdout -FullStdOutLogOutput\r\n' "$EXE" "$UPROJ" "$SCRIPT" "$R" > $D/$BAT ;;
  game)
    T=$1; shift; MAP=${1:-/Game/Maps/Range_Main}; shift || true
    printf '@echo off\r\n"%s" "%s" %s -game -RenderOffScreen -unattended -NoSound -nosplash -Multiprocess -ResX=1600 -ResY=900 -stdout -FullStdOutLogOutput %s\r\n' "$GEXE" "$UPROJ" "$MAP" "$*" > $D/$BAT ;;
  *) echo "bad mode"; exit 2 ;;
esac
cd $D
rc=0; ~/.cache/ue_destruction/heavy.sh $T cmd.exe /c $BAT || rc=$?
rm -f $D/$BAT; exit $rc
