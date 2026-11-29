#!/bin/bash
# FXTEST offscreen harness run (no window, no sound) on the FXTEST shadow build.
#   run_test.sh <suite: dest|boom|water|fx|all> <tag> [extra -BRDest* args, e.g. -BRDestPerMat=1 -BRDestPick=sandbag]
# Stills + summary.json -> C:/Users/confido_employee/ue_shots/destruction/<tag>/ ; contact sheet <tag>/SHEET*.jpg
# Uses ~/.cache/ue_destruction/heavy.sh (one heavy UE process across agents, waits for >= 8 GB free).
SUITE=${1:?suite}; TAG=${2:?tag}; shift 2
PROJ=${BRDEST_PROJ:-'C:\Users\confido_employee\ue_shadow_dest_fxtest\BallisticRangeUE\BallisticRangeUE.uproject'}
OUTW="C:/Users/confido_employee/ue_shots/destruction/$TAG"
OUT=/mnt/c/Users/confido_employee/ue_shots/destruction/$TAG
mkdir -p $OUT
BAT=/mnt/c/Users/confido_employee/fxtest_run_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -ResX=1280 -ResY=720 -BRDestTest -BRDestSuite=%s -BRDestOut=%s %s -stdout -FullStdOutLogOutput\r\n' "$PROJ" "$SUITE" "$OUTW" "$*" > $BAT
cd /mnt/c/Users/confido_employee
LOG=$OUT/run.log
t0=$(date +%s)
rc=0; ~/.cache/ue_destruction/heavy.sh ${BRDEST_TIMEOUT:-2400} cmd.exe /c fxtest_run_$$.bat > $LOG 2>&1 || rc=$?
rm -f $BAT
echo "rc=$rc wall $(( $(date +%s) - t0 )) s log $LOG"
grep -E "BRDESTTEST (begin|scan|materials|planned|done|timeout)|Error: |Fatal|Assertion failed" $LOG | head -30
ls $OUT/*.png 2>/dev/null | wc -l
# per-hit lines of the harness + the substrate / boom / water logs (timings) for the review
grep -aE "BRDESTTEST (hit|fire|explode|drop|water)|BRDEST |BRBOOM|BRWATER|LogBRDest|Ensure|Error: " $LOG | cut -c1-400 > $OUT/hits.txt
echo "hits.txt: $(grep -c 'BRDESTTEST hit' $OUT/hits.txt) harness hits, $(grep -c 'BRDEST ' $OUT/hits.txt) substrate lines"
[ -f $OUT/summary.json ] && ~/ai-video/venv/bin/python -I /mnt/c/Users/confido_employee/ue_scripts/destruction_fxtest/contact_sheet.py $OUT
exit $rc
