#!/bin/bash
# Prints the PID(s) of UnrealEditor processes on the REAL project (the user's game, or LEAD working in the real tree); empty = none.
# Read-only (agent QA). Shadows (ue_shadow_dest_*) do not match.
powershell.exe -NoProfile -c "Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%'\" | Where-Object { \$_.CommandLine -like '*\\Users\\confido_employee\\BallisticRangeUE\\BallisticRangeUE.uproject*' } | ForEach-Object { \$_.ProcessId }" 2>/dev/null | tr -d '\r' | grep -E '^[0-9]+$'
