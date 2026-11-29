#!/bin/bash
# apply_retry.sh -- run ue_scripts/polish/apply_look.py until Range_Terrain saves (other UE processes lock the .umap while they
# have Range_Main loaded). Waits for a moment with no other UnrealEditor process, up to ~2 h.
LOG=/mnt/c/Users/confido_employee/ue_scripts/hillclimb/var/apply_retry.log
for i in $(seq 1 40); do
  n=$(/mnt/c/Windows/System32/tasklist.exe | grep -c -i "UnrealEditor")
  if [ "$n" = "0" ]; then
    ~/tools/bin/ue-py /mnt/c/Users/confido_employee/ue_scripts/polish/apply_look.py 1200 > $LOG 2>&1
    if grep -q "apply_look saved=True" $LOG; then echo "SAVED (try $i)"; exit 0; fi
    echo "try $i: save failed"
  fi
  sleep 120
done
echo "GAVE UP"; exit 1
