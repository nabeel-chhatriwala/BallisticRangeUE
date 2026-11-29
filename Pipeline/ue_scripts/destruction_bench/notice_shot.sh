#!/bin/bash
# Governor notice look check (agent QA): offscreen -game run (screenshots WITH the UI: "shot showui" - HighResShot leaves out Slate overlays), the governor changes the level twice (br.perf.force 2, then 0 =
# automatic), a high-res screenshot 0.6 s after each change (notice fully faded in), then stop our own process.
# Output: <out>/notice.log + the screenshots copied to <out>/ (from the shadow's Saved/Screenshots).
#   notice_shot.sh <tag> [--project <WSL project dir>]
set -u
TAG=${1:?tag}; shift
P=/mnt/c/Users/confido_employee/ue_shadow_dest_qa/BallisticRangeUE
while [ $# -gt 0 ]; do case "$1" in --project) P=$2; shift 2;; *) shift;; esac; done
PW=$(echo "$P" | sed -E 's#^/mnt/([a-z])/#\U\1:/#' | tr '/' '\\')
OUT=/mnt/c/Users/confido_employee/ue_shots/destruction/gov/$TAG; OUTW="C:/Users/confido_employee/ue_shots/destruction/gov/$TAG"
mkdir -p "$OUT"; rm -f "$P/Saved/BRLive/inbox.txt"
SHOTS="$P/Saved/Screenshots/WindowsEditor"; mkdir -p "$SHOTS"; T0=$(date +%s)
BAT=/mnt/c/Users/confido_employee/notice_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s\\BallisticRangeUE.uproject" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -nosplash -Multiprocess -DisablePython -ResX=1600 -ResY=900 -noticetest_%s -abslog=%s/notice.log\r\n' "$PW" "$TAG" "$OUTW" > $BAT
cd /mnt/c/Users/confido_employee
~/.cache/ue_destruction/heavy.sh 900 cmd.exe /c $(basename $BAT) > $OUT/heavy.out 2>&1 &
HPID=$!
mypid() { powershell.exe -NoProfile -c "Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%'\" | Where-Object { \$_.CommandLine -like '*noticetest_$TAG*' } | ForEach-Object { \$_.ProcessId }" 2>/dev/null | tr -d '\r' | head -1; }
live() { ~/tools/bin/br-live --project "$P" "$@" >> $OUT/steps.txt 2>&1; }
for i in $(seq 1 240); do grep -aq "BRPERF start" $OUT/notice.log 2>/dev/null && break; sleep 5; done
sleep 30
live "br.perf.force 2"; sleep 0.6; live "shot showui"; sleep 4
live "br.perf.force 0"; live "br.perf.budget 0.5"; live "br.perf.force 1"; sleep 0.6; live "shot showui"; sleep 4
PID=$(mypid); [ -n "$PID" ] && powershell.exe -NoProfile -c "Stop-Process -Id $PID -Force" 2>/dev/null
wait $HPID 2>/dev/null; rm -f $BAT
find "$SHOTS" -newermt "@$T0" -name "*.png" -exec cp {} "$OUT/" \;
ls -la $OUT/*.png 2>/dev/null
