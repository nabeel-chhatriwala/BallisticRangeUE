#!/bin/bash
# TERRAIN (wave 3) runner (shadow project only unless PROJ_ROOT is set). usage:
#   td.sh py  <script.py> [timeout_s]        headless editor python (-nullrhi)
#   td.sh gpu <script.py> [timeout_s]        editor python with GPU, offscreen (shader compiles, Nanite builds, captures)
#   td.sh game <timeout_s> <extra args...>   offscreen -game Range_Main (1920x1080)
# Everything goes through ~/.cache/ue_destruction/heavy.sh (2 slots, memory / disk gates). Log: $TD_LOG (default
# ~/.cache/ue_destruction/wave3/terrain/logs/<mode>_<pid>.log). Prints the Windows PID of the UE process it started.
set -u
MODE=$1; shift
ROOTW=${PROJ_ROOT:-'C:\Users\confido_employee\ue_shadow_dest_terrain\BallisticRangeUE'}
UPROJ="$ROOTW\\BallisticRangeUE.uproject"
EXE='C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
GEXE='C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe'
D=/mnt/c/Users/confido_employee/ue_shadow_dest_terrain
LD=~/.cache/ue_destruction/wave3/terrain/logs; mkdir -p $LD
BAT=td_run_$$.bat
case $MODE in
  py|gpu)
    SCRIPT=$(wslpath -w "$(realpath "$1")"); T=${2:-1200}
    if [ $MODE = py ]; then R='-nullrhi'; else R='-AllowCommandletRendering -RenderOffScreen -NoSound'; fi
    printf '@echo off\r\n"%s" "%s" -run=pythonscript -script="%s" -unattended %s -nosplash -stdout -FullStdOutLogOutput\r\n' "$EXE" "$UPROJ" "$SCRIPT" "$R" > $D/$BAT ;;
  game)
    T=$1; shift
    printf '@echo off\r\n"%s" "%s" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -Multiprocess -NoSound -nosplash -ResX=1920 -ResY=1080 -stdout -FullStdOutLogOutput %s\r\n' "$GEXE" "$UPROJ" "$*" > $D/$BAT ;;
  *) echo "bad mode"; exit 2 ;;
esac
LOG=${TD_LOG:-$LD/${MODE}_$$.log}
cd $D
rc=0; ~/.cache/ue_destruction/heavy.sh $T cmd.exe /c $BAT > "$LOG" 2>&1 || rc=$?
rm -f $D/$BAT
echo "rc=$rc log=$LOG"
exit $rc
