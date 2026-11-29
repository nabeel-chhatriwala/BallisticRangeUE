#!/bin/bash
# world3 runner: run.sh <cpu|gpu> <script.py> [timeout] [tag]  -> full log ~/.cache/ue_world3/logs/<script>.log; prints tag lines + errors
# env: NOWAIT=1 skip waiting for other UnrealEditor processes; W3ARGS -> written to w3args.json for the script
M=$1; S=$2; T=${3:-1800}; TAG=${4:-W3}
H=/mnt/c/Users/confido_employee/ue_scripts/world3
LD=~/.cache/ue_world3/logs; mkdir -p $LD
LOG=$LD/$(basename $S .py)${LOGSUF}.log
for i in $(seq 1 60); do
  fv=$(powershell.exe -NoProfile -Command "(Get-CimInstance Win32_OperatingSystem).FreeVirtualMemory" | tr -d '\r')
  [ "${fv:-0}" -gt 8000000 ] && break
  echo "waiting for memory (free commit ${fv} KB)"; sleep 30
done
for i in $(seq 1 $([ -n "$NOWAIT" ] && echo 0 || echo 40)); do
  n=$(powershell.exe -NoProfile -Command "@(Get-Process -ErrorAction SilentlyContinue | Where-Object { \$_.ProcessName -match '^UnrealEditor' -and \$_.MainWindowTitle -eq '' }).Count" | tr -d '\r')
  [ "${n:-0}" -eq 0 ] && break
  [ $i -eq 1 ] && echo "waiting for $n other UnrealEditor-Cmd process(es) to exit"; sleep 20
done
printf '{"cap": "%s", "shots": "%s"}' "${W3CAP:-cap.json}" "${W3SHOTS:-}" > $H/_args.json
if [ $M = gpu ]; then W=~/tools/bin/ue-py-gpu; else W=~/tools/bin/ue-py; fi
$W $H/$S $T > $LOG 2>&1; rc=$?
grep -a -E "$TAG|LogPython: Error|Error: |Fatal error|Assertion failed|Traceback" $LOG | grep -v "LogMaterial\|LogShader" | sed 's/^\[[^]]*\]\[[^]]*\]//' | cut -c1-400 | tail -${TAIL:-200}
echo "rc=$rc log=$LOG"
