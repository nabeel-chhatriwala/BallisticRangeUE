#!/bin/bash
# start an offscreen -game on the HUMANASSET shadow in the background and wait until the live inbox answers
PROJ=/mnt/c/Users/confido_employee/ue_shadow_dest_humanasset/BallisticRangeUE
OUT=${1:-$HOME/.cache/ue_destruction/wave4/humanasset/live}; mkdir -p $OUT
rm -f $PROJ/Saved/BRLive/inbox.txt
nohup /mnt/c/Users/confido_employee/ue_scripts/human/hu.sh game 2400 /Game/Maps/Range_Main > $OUT/game.log 2>&1 &
for i in $(seq 1 120); do ~/tools/bin/br-live --project $PROJ "stat unit" > /dev/null 2>&1 && break; sleep 5; done
sleep 25; echo "game up ($((i*5)) s)"
