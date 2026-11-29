#!/bin/bash
# W9 MHGEN: run one Python script in the MHGen project (content-only MetaHuman generation project) through br-job.
#   mhgen_run.sh <script.py (WSL path under /mnt/c)> [--render] [--timeout S] [--name label] [-- extra UE args]
# Headless (default): UnrealEditor-Cmd -run=pythonscript -nullrhi. --render: -RenderOffScreen (GPU, no window), kind render.
# One MHGen editor at a time (flock /tmp/mhgen_editor.lock). Log: ue_scripts/mh/logs/<name>.log
set -u
S=$1; shift
KIND=headless; EDITOR=0; T=3600; NAME=$(basename "$S" .py)-$(date +%H%M%S); EXTRA=""
while [ $# -gt 0 ]; do case $1 in
  --render) KIND=render; shift;;
  --editor) KIND=render; EDITOR=1; shift;; --timeout) T=$2; shift 2;; --name) NAME=$2; shift 2;; --) shift; EXTRA="$*"; break;; *) echo "bad arg $1"; exit 2;; esac; done
MH=/mnt/c/Users/confido_employee/ue_scripts/mh
LOGW="C:\\Users\\confido_employee\\ue_scripts\\mh\\logs\\$NAME.log"
SW=$(wslpath -w "$(realpath "$S")")
if [ $KIND = headless ]; then RHI="-nullrhi"; else RHI="-RenderOffScreen -ResX=1280 -ResY=720"; fi
BAT=/mnt/c/Users/confido_employee/ue_mhgen/run_$NAME.bat
if [ $EDITOR = 1 ]; then
  # full editor (ticks: async synthesis / texture compiles finish), no window (-RenderOffScreen); the job script is run by
  # MHGen's init_unreal.py from startup_job.txt and must quit the editor itself (mhlib.run_ticked)
  # the .bat writes startup_job.txt itself, i.e. only once br-job admitted it (inside the MHGen lock)
  printf '@echo off\r\necho %s> "C:\\Users\\confido_employee\\ue_mhgen\\startup_job.txt"\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "C:\\Users\\confido_employee\\ue_mhgen\\MHGen\\MHGen.uproject" -RenderOffScreen -unattended -nosplash -nosound -LiveCoding=false -ResX=1280 -ResY=720 -abslog="%s" -brjob_mhgen_%s %s\r\n' "$SW" "$LOGW" "$NAME" "$EXTRA" > $BAT
else
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "C:\\Users\\confido_employee\\ue_mhgen\\MHGen\\MHGen.uproject" -run=pythonscript -script="%s" -unattended -nosplash -LiveCoding=false %s -abslog="%s" -brjob_mhgen_%s %s\r\n' "$SW" "$RHI" "$LOGW" "$NAME" "$EXTRA" > $BAT
fi
cd /mnt/c/Users/confido_employee/ue_mhgen
echo "[mhgen_run] $(date +%T) $NAME kind=$KIND script=$S"
T0=$(date +%s)
EST=""; [ $EDITOR = 1 ] && EST="--est 10"
flock -x /tmp/mhgen_editor.lock ~/tools/bin/br-job run --kind $KIND $EST --area mhgen --name "$NAME" --timeout $T --tag "brjob_mhgen_$NAME" -- cmd.exe /c "run_$NAME.bat" < /dev/null
rc=$?
rm -f $BAT /mnt/c/Users/confido_employee/ue_mhgen/startup_job.txt  # never leave a pending startup job behind
echo "[mhgen_run] $(date +%T) $NAME rc=$rc wall=$(( $(date +%s)-T0 ))s log=$MH/logs/$NAME.log"
exit $rc
