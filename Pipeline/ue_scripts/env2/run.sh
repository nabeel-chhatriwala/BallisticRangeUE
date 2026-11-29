#!/bin/bash
# env2 runner: run.sh <cpu|gpu> <script.py> [timeout] [tag]  -> full log in ~/.cache/ue_env2/logs/<script>.log, prints tag lines + python errors
M=$1; S=$2; T=${3:-1800}; TAG=${4:-ENV2}
H=/mnt/c/Users/confido_employee/ue_scripts/env2
LD=~/.cache/ue_env2/logs; mkdir -p $LD
LOG=$LD/$(basename $S .py).log
# memory gate: wait for >= 8 GB free commit
for i in $(seq 1 60); do
  fv=$(powershell.exe -NoProfile -Command "(Get-CimInstance Win32_OperatingSystem).FreeVirtualMemory" | tr -d '\r')
  [ "${fv:-0}" -gt 8000000 ] && break
  echo "waiting for memory (free commit ${fv} KB)"; sleep 30
done
# exclusivity for asset writes: wait (max ~40 min) until no other UnrealEditor process is running (they hold package files open)
for i in $(seq 1 $([ -n "$NOWAIT" ] && echo 0 || echo 15)); do
  n=$(powershell.exe -NoProfile -Command "@(Get-Process -ErrorAction SilentlyContinue | Where-Object { \$_.ProcessName -match '^UnrealEditor' }).Count" | tr -d '\r')
  [ "${n:-0}" -eq 0 ] && break
  [ $i -eq 1 ] && echo "waiting for $n other UnrealEditor process(es) to exit"; sleep 20
done
if [ $M = shadow ]; then
  $H/shadow_env2.sh py $H/$S $T > /dev/null; rc=$?; LOG=$LD/shadow_$(basename $S .py).log
else
  if [ $M = gpu ]; then W=~/tools/bin/ue-py-gpu; else W=~/tools/bin/ue-py; fi
  $W $H/$S $T > $LOG 2>&1; rc=$?
fi
grep -a -E "$TAG|LogPython: Error|Fatal error|Assertion failed" $LOG | sed 's/^\[[^]]*\]\[[^]]*\]//' | cut -c1-400
echo "rc=$rc log=$LOG"
