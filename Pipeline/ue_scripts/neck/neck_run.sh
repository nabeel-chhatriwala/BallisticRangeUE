#!/bin/bash
# W9 NECK: run one UE Python script in the mhneck shadow (Content = real Content junction) through br-job.
#   neck_run.sh <script.py (WSL path under /mnt/c)> [--render] [--timeout S] [--name label] [-- extra UE args]
set -u
S=$1; shift
KIND=headless; T=1800; NAME=$(basename "$S" .py)-$(date +%H%M%S); EXTRA=""
while [ $# -gt 0 ]; do case $1 in
  --render) KIND=render; shift;; --timeout) T=$2; shift 2;; --name) NAME=$2; shift 2;; --) shift; EXTRA="$*"; break;; *) echo "bad arg $1"; exit 2;; esac; done
D=/mnt/c/Users/confido_employee/ue_scripts/neck
LOGW="C:\\Users\\confido_employee\\ue_scripts\\neck\\logs\\$NAME.log"
SW=$(wslpath -w "$(realpath "$S")")
if [ $KIND = headless ]; then RHI="-nullrhi"; else RHI="-AllowCommandletRendering -RenderOffScreen -ResX=1280 -ResY=720"; fi
SH=/mnt/c/Users/confido_employee/ue_shadow_dest_mhneck
BAT=$SH/run_$NAME.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "C:\\Users\\confido_employee\\ue_shadow_dest_mhneck\\BallisticRangeUE\\BallisticRangeUE.uproject" -run=pythonscript -script="%s" -unattended -nosplash -LiveCoding=false %s -abslog="%s" -brjob_mhneck_%s %s\r\n' "$SW" "$RHI" "$LOGW" "$NAME" "$EXTRA" > $BAT
cd $SH
echo "[neck_run] $(date +%T) $NAME kind=$KIND script=$S"
T0=$(date +%s)
~/tools/bin/br-job run --kind $KIND --area mhneck --name "$NAME" --timeout $T --tag "brjob_mhneck_$NAME" -- cmd.exe /c "run_$NAME.bat" < /dev/null
rc=$?
rm -f $BAT
echo "[neck_run] $(date +%T) $NAME rc=$rc wall=$(( $(date +%s)-T0 ))s log=$D/logs/$NAME.log"
exit $rc
