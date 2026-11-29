#!/bin/bash
# Unreal Insights export of a traced bench run (agent QA): <run dir>/bench.utrace -> <run dir>/gt_events.csv.gz
# (every game-thread timing event: TimerName, StartTime, EndTime, Depth), for insights_gt.py. CPU / memory only, no GPU.
#   insights_export.sh <bench out dir (WSL path)>
set -u
D=${1:?run dir}
[ -f "$D/bench.utrace" ] || { echo "no $D/bench.utrace"; exit 1; }
W=$(echo "$D" | sed -E 's#^/mnt/([a-z])/#\U\1:/#')
BAT=/mnt/c/Users/confido_employee/insights_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealInsights.exe" -OpenTraceFile="%s/bench.utrace" -NoUI -AutoQuit -ABSLOG="%s/insights.log" -ExecOnAnalysisCompleteCmd="TimingInsights.ExportTimingEvents %s/gt_events.csv -threads=GameThread -columns=TimerName,StartTime,EndTime,Depth"\r\n' "$W" "$W" "$W" > $BAT
cd /mnt/c/Users/confido_employee
~/.cache/ue_destruction/heavy.sh 1500 cmd.exe /c "$(basename $BAT)" > "$D/insights.out" 2>&1
rm -f $BAT
[ -f "$D/gt_events.csv" ] || { echo "export failed (see $D/insights.log)"; exit 2; }
gzip -1 -f "$D/gt_events.csv" && ls -la "$D/gt_events.csv.gz"
# render thread too (F2: the Medium tail is render-thread spikes of 50-350 ms with the GPU at 10-30 ms)
if [ "${RT:-1}" = 1 ]; then
  printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealInsights.exe" -OpenTraceFile="%s/bench.utrace" -NoUI -AutoQuit -ABSLOG="%s/insights_rt.log" -ExecOnAnalysisCompleteCmd="TimingInsights.ExportTimingEvents %s/rt_events.csv -threads=RenderThread* -columns=TimerName,StartTime,EndTime,Depth"\r\n' "$W" "$W" "$W" > $BAT
  ~/.cache/ue_destruction/heavy.sh 1500 cmd.exe /c "$(basename $BAT)" > "$D/insights_rt.out" 2>&1
  rm -f $BAT
  [ -f "$D/rt_events.csv" ] && gzip -1 -f "$D/rt_events.csv" && ls -la "$D/rt_events.csv.gz"
fi
