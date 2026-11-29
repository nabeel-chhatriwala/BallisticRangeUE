#!/bin/bash
# HUMANASSET offscreen -game test on the HUMANASSET shadow: spawn variants, idle animation, screenshots (front / side /
# face close-up), bullet trace + br.Fire bone report, ragdoll + joint-angle report.
#   test_game.sh <tag> <id|all> [extra br-live commands file]
# Output: ~/.cache/ue_destruction/wave4/humanasset/test_<tag>/ (log excerpts, outbox), screenshots copied there.
set -u
TAG=${1:?tag}; WHO=${2:-m01}
H=/mnt/c/Users/confido_employee/ue_scripts/human
PROJ=/mnt/c/Users/confido_employee/ue_shadow_dest_humanasset/BallisticRangeUE
OUT=~/.cache/ue_destruction/wave4/humanasset/test_$TAG; mkdir -p $OUT
SHOTS=$PROJ/Saved/Screenshots/WindowsEditor
rm -f $PROJ/Saved/BRLive/inbox.txt
mkdir -p $SHOTS; ls $SHOTS > $OUT/shots_before.txt 2>/dev/null
( $H/hu.sh game 1500 /Game/Maps/Range_Main > $OUT/game.log 2>&1 ) &
GP=$!
L() { ~/tools/bin/br-live --project $PROJ "$@" >> $OUT/outbox.txt 2>&1; }
for i in $(seq 1 120); do
  ~/tools/bin/br-live --project $PROJ "stat unit" > /dev/null 2>&1 && break
  sleep 5
done
echo "game up after ~$((i*5)) s" | tee -a $OUT/notes.txt
sleep 25   # sublevels stream in
[ "$WHO" != none ] && L "br.human.Spawn $WHO 1000 0 0 180 gap=120"
sleep ${SPAWNWAIT:-45}   # streaming + async shader compilation of the new materials
L "br.human.Report bodies"
sleep 1
grep -a "BRH" $OUT/game.log | tail -40 > $OUT/spawn.txt
echo done-spawn
# camera positions are computed by the caller from the reported pelvis location (see run section below)
[ -n "${3:-}" ] && while read -r c; do [ -z "$c" ] && continue; case "$c" in sleep*) eval "$c";; *) L "$c";; esac; done < "$3"
sleep 3
L "quit"
sleep 20
wait $GP 2>/dev/null
ls $SHOTS > $OUT/shots_after.txt
for f in $(comm -13 $OUT/shots_before.txt $OUT/shots_after.txt); do cp "$SHOTS/$f" $OUT/; done
grep -a -E "BRH|LogBRHumanAsset|Error|Warning: .*BRHuman" $OUT/game.log | grep -v "LogWindows" | tail -150 > $OUT/brh_log.txt
echo "test $TAG finished"
