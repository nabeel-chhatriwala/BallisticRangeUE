#!/bin/bash
# FXTEST: water suite against LAKE's PRIVATE content copy (the carved basin exists only there until the LEAD applies it).
# Temporarily re-points MY shadow's Content junction (C:\Users\confido_employee\ue_shadow_dest_fxtest\BallisticRangeUE\Content)
# from the real Content to LAKE's shadow Content, runs the harness (read-only -game run), and ALWAYS points it back.
# Only the junction itself is removed (cmd rmdir without /s) - never the content behind it.
#   water_on_lake_content.sh <tag> [extra -BRDest* args]
TAG=${1:?tag}; shift
SH='C:\Users\confido_employee\ue_shadow_dest_fxtest\BallisticRangeUE\Content'
REAL='C:\Users\confido_employee\BallisticRangeUE\Content'
LAKE='C:\Users\confido_employee\ue_shadow_dest_lake\BallisticRangeUE\Content'
SHW=/mnt/c/Users/confido_employee/ue_shadow_dest_fxtest/BallisticRangeUE/Content
cd /mnt/c/Users/confido_employee
relink() {   # $1 = target
  cmd.exe /c rmdir "$SH" < /dev/null
  cmd.exe /c mklink /J "$SH" "$1" < /dev/null
}
restore() { relink "$REAL"; echo "junction restored -> real Content"; ls "$SHW/Maps" | head -2; }
trap restore EXIT
# sanity: it must be a junction / reparse point (rmdir without /s refuses a non-empty real directory anyway)
fsutil_out=$(cmd.exe /c fsutil reparsepoint query "$SH" < /dev/null 2>&1 | tr -d '\r' | head -2)
echo "$fsutil_out" | grep -qi "Mount Point\|Tag value" || { echo "Content is not a junction - abort"; trap - EXIT; exit 2; }
relink "$LAKE"
ls "$SHW/BRWater" > /dev/null || { echo "LAKE content not visible"; exit 3; }
/mnt/c/Users/confido_employee/ue_scripts/destruction_fxtest/run_test.sh water "$TAG" "$@"
