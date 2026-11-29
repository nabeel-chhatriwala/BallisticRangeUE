#!/bin/bash
# LAKE agent runner (shadow project only). usage:
#   lk.sh py  <script.py> [timeout_s]   headless editor python (-nullrhi)
#   lk.sh gpu <script.py> [timeout_s]   editor python with GPU, offscreen (shader compiles, captures)
#   lk.sh game <timeout_s> <extra args...>  offscreen -game Range_Main
# Runs through ~/.cache/ue_destruction/heavy.sh (one heavy UE process across agents, waits for 8 GB free).
# PROJ_ROOT overrides the project (default: the LAKE shadow).
set -e
MODE=$1; shift
ROOTW=${PROJ_ROOT:-'C:\Users\confido_employee\ue_shadow_dest_lake\BallisticRangeUE'}
UPROJ="$ROOTW\\BallisticRangeUE.uproject"
EXE='C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
GEXE='C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe'
D=/mnt/c/Users/confido_employee/ue_shadow_dest_lake
BAT=run_$$.bat
case $MODE in
  py|gpu)
    SCRIPT=$(wslpath -w "$(realpath "$1")"); T=${2:-1200}
    if [ $MODE = py ]; then R='-nullrhi'; else R='-AllowCommandletRendering -RenderOffScreen -NoSound'; fi
    printf '@echo off\r\n"%s" "%s" -run=pythonscript -script="%s" -unattended %s -nosplash -stdout -FullStdOutLogOutput\r\n' "$EXE" "$UPROJ" "$SCRIPT" "$R" > $D/$BAT ;;
  game)
    T=$1; shift
    printf '@echo off\r\n"%s" "%s" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -NoSound -nosplash -ResX=1920 -ResY=1080 -stdout -FullStdOutLogOutput %s\r\n' "$GEXE" "$UPROJ" "$*" > $D/$BAT ;;
  *) echo "bad mode"; exit 2 ;;
esac
cd $D
rc=0; ~/.cache/ue_destruction/heavy.sh $T cmd.exe /c $BAT || rc=$?
rm -f $D/$BAT; exit $rc
