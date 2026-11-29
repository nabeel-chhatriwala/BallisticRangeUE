#!/bin/bash
# Scripted OFFSCREEN -game session (WEAPONS-3 autotest: -BRWeaponAutotest3) on the HERO shadow build, A/B by cvar.
# The autotest writes fixed names into ue_shots/weapons3/: those (WEAPONS-3's stills) are backed up first and restored after;
# this run's shots are moved to ue_shots/hero/game_<tag>_*.png.
# usage: game_hero.sh <tag> <hero 0|1> [extra args]
TAG=$1; HERO=$2; shift 2
W3=/mnt/c/Users/confido_employee/ue_shots/weapons3
BK=$HOME/.cache/ue_hero/w3_backup
mkdir -p $BK /mnt/c/Users/confido_employee/ue_shots/hero
[ -z "$(ls $BK 2>/dev/null)" ] && cp -p $W3/*.png $BK/
SH=/mnt/c/Users/confido_employee/ue_shadow_hero
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "C:\\Users\\confido_employee\\ue_shadow_hero\\BallisticRangeUE\\BallisticRangeUE.uproject" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -ResX=1600 -ResY=900 -BRWeaponAutotest3 -dpcvars=br.vm.Hero=%s %s -stdout -FullStdOutLogOutput\r\n' "$HERO" "$*" > $SH/game_$$.bat
mkdir -p $W3/_run; t0=$(date +%s)
cd $SH; rc=0; flock -s /tmp/ue.lock timeout 1500 cmd.exe /c game_$$.bat < /dev/null > $HOME/.cache/ue_hero/logs/game_$TAG.log 2>&1 || rc=$?
rm -f $SH/game_$$.bat
for f in $W3/g3_*.png; do
  if [ $(stat -c %Y "$f") -ge $t0 ]; then mv "$f" /mnt/c/Users/confido_employee/ue_shots/hero/game_${TAG}_$(basename $f | sed 's/^g3_//'); fi
done
cp -p $BK/*.png $W3/
grep -o "BRAUTO3 screenshot [0-9a-z_]*\|viewmodel [a-z0-9]*: .*" $HOME/.cache/ue_hero/logs/game_$TAG.log | head -40
exit $rc
