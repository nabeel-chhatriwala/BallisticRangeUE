#!/bin/bash
# HUMANASSET shadow build = ~/.cache/ue_destruction/shadow_build.sh humanasset, except that the other wave-4 areas' in-progress
# files (Human/BRBlood*, BRBodyPhys*, BRWound*, BRVitals*, BRGore*) are left out of MY shadow so their mid-edit compile errors
# cannot block the asset pipeline (nothing outside those sets includes them; ABRHumanTarget creates their components by
# class name). Same disk check, build lock and UBT call as shadow_build.sh.
set -e
SRC=/mnt/c/Users/confido_employee/BallisticRangeUE
ROOT=/mnt/c/Users/confido_employee/ue_shadow_dest_humanasset
WROOT='C:\Users\confido_employee\ue_shadow_dest_humanasset'
DST=$ROOT/BallisticRangeUE
for i in $(seq 1 120); do
  dfree=$(df -BG --output=avail /mnt/c | tail -1 | tr -dc 0-9)
  [ "${dfree:-0}" -ge 8 ] && break
  echo "hu_build.sh: only ${dfree} GB free on C:, waiting" >&2; sleep 30
done
EX=(--exclude 'Human/BRBlood*' --exclude 'Human/BRBodyPhys*' --exclude 'Human/BRWound*' --exclude 'Human/BRVitals*' --exclude 'Human/BRGore*')
rsync -rlpD --checksum --delete --delete-excluded "${EX[@]}" "$SRC/Source/" "$DST/Source/"
rsync -rlpD --checksum --delete "$SRC/Config/" "$DST/Config/"
cp "$SRC/BallisticRangeUE.uproject" "$DST/"
cd "$ROOT"
flock /tmp/ue_dest_build.lock timeout 2400 cmd.exe /c build_shadow.bat < /dev/null
