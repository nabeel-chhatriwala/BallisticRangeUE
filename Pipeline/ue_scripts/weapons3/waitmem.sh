#!/bin/bash
# waitmem.sh <GB> : block until Windows free commit >= GB (checks every 20 s, max ~40 min)
NEED=${1:-9}
for i in $(seq 1 120); do
  F=$(powershell.exe -NoProfile -Command "[math]::Round((Get-CimInstance Win32_OperatingSystem).FreeVirtualMemory/1MB,1)" | tr -d '\r')
  if awk "BEGIN{exit !($F >= $NEED)}"; then echo "free commit $F GB"; exit 0; fi
  sleep 20
done
echo "timeout waiting for memory ($F GB)"; exit 1
