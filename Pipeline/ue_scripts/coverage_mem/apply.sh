#!/bin/bash
# Runs apply_tree_nocollision.py on the REAL project. Refuses while ANY UnrealEditor process runs (the user's game, agent
# games, editors): it re-saves /Game/Maps/Range_Veg, which a running game / editor holds open. Env: BRCOVMEM_DRY=1, BRCOVMEM_UNDO=1.
set -u
D=/mnt/c/Users/confido_employee/ue_scripts/coverage_mem
n=$(powershell.exe -NoProfile -Command "@(Get-Process -ErrorAction SilentlyContinue | Where-Object { \$_.ProcessName -match '^UnrealEditor' }).Count" | tr -d '\r')
if [ "${n:-1}" -ne 0 ]; then echo "REFUSED: $n UnrealEditor process(es) running (the user's game?). Close them first."; exit 3; fi
fv=$(powershell.exe -NoProfile -Command "(Get-CimInstance Win32_OperatingSystem).FreeVirtualMemory" | tr -d '\r')
if [ "${fv:-0}" -lt 8000000 ]; then echo "REFUSED: free commit ${fv} KB < 8 GB"; exit 4; fi
mkdir -p ~/.cache/coverage_mem; LOG=~/.cache/coverage_mem/apply_$(date +%m%d_%H%M).log
export BRCOVMEM_DRY=${BRCOVMEM_DRY:-0} BRCOVMEM_UNDO=${BRCOVMEM_UNDO:-0}; export WSLENV="${WSLENV:+$WSLENV:}BRCOVMEM_DRY:BRCOVMEM_UNDO"   # pass to the Windows process
~/tools/bin/ue-py $D/apply_tree_nocollision.py 1800 > $LOG 2>&1; rc=$?
grep -a -E "BRCOVMEM|LogPython: Error|Fatal error" $LOG | sed 's/^\[[^]]*\]\[[^]]*\]//' | cut -c1-300
echo "rc=$rc log=$LOG"
