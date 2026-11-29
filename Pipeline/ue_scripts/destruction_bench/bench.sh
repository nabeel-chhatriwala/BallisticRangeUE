#!/bin/bash
# Destruction benchmark (agent QA, wave 2 phase 0). Deterministic, replayable; offscreen -game run + BR.MeshOps reference checks.
#
#   bench.sh <tag> [--project <C:\...\X.uproject>] [--regen] [--replay <commands.json>] [--only case1,case2] [--quick]
#            [--no-meshops] [--meshops-all] [--stills 0|1] [--fps 60] [--res 960x540] [--trace] [--timeout 2400] [--extra "<game args>"]
#            [--set w2|rec|sus|ter|cov|soak|gov|w3|all (comma list)] [--quality cine|medium|auto] [--soak-s 600] [--gov-log] [--csv]
#
#   WAVE 3 (QA): --set picks case sets (default w2 = the wave-2 cases, replayed from shotlist_v1.json); the wave-3 sets are
#   generated each run (their shots re-resolve pieces at run time): rec = recursion (melon / cinder / pine / glass / drum),
#   sus = sustained 600 rounds + 3 blasts (governor automatic, capped at the run's quality), ter = 200 rounds into ground /
#   berm + 5 blasts, cov = tree / AR500 / chain-link / shed, soak = 10 min random fire + key H restore check, w3 = rec,sus,
#   ter,cov. --quality pins the scalability level with the governor (-BRPerfForce; cine = 4 default, medium = 1, auto =
#   governor free). NOTE: "-ExecCmds=scalability 1" does nothing in this project (ECVF_SetByScalability < the ini's
#   SystemSettings priority); on builds without the governor --quality medium sets sg.* from the console instead.
#
#   default project : the QA shadow (C:\Users\confido_employee\ue_shadow_dest_qa\BallisticRangeUE\BallisticRangeUE.uproject)
#   default shots   : ue_scripts/destruction_bench/shotlist_v1.json (replayed: identical commands every run); --regen re-resolves
#                     targets from the level (writes <out>/commands.json; copy it over shotlist_v1.json to make it canonical)
#   --quick         : flag poles, plank, sheet panel, barrier, glass pane, pallet, post under load, 1 kg cluster blast
#   -Multiprocess   : skips the editor's startup UBT "-Mode=ValidatePlatforms" call, which otherwise BLOCKS the launch while any
#                     shadow build holds the UBT mutex (LEAD's 12:1x meshops hang); also no config / log-cleanup writes.
#   output          : C:\Users\confido_employee\ue_shots\destruction\bench\<tag>\  (bench.json, bench_frames.csv, commands.json,
#                     bench_summary.json, run.log, meshops.log, stills) + one line appended to
#                     ~/.cache/ue_destruction/wave2/qa/bench_history.txt
#   compare         : ue_scripts/destruction_bench/bench_compare.py <tagA> <tagB>
# Every UE process goes through ~/.cache/ue_destruction/heavy.sh; a run that times out is stopped by PID (only ours).
set -u
TAG=${1:?tag}; shift
HERE=/mnt/c/Users/confido_employee/ue_scripts/destruction_bench
PROJ='C:\Users\confido_employee\ue_shadow_dest_qa\BallisticRangeUE\BallisticRangeUE.uproject'
REPLAY="$HERE/shotlist_v1.json"
ONLY=""; MESHOPS=Penetration; STILLS=1; FPS=60; RES=960x540; TRACE=0; TO=2400; EXTRA=""; SET=w2; QUALITY=cine; SOAKS=600; GOVLOG=0; TO_SET=0
while [ $# -gt 0 ]; do
  case "$1" in
    --project) PROJ=$2; shift 2;;
    --regen) REPLAY=""; shift;;
    --replay) REPLAY=$2; shift 2;;
    --only) ONLY=$2; shift 2;;
    --quick) ONLY="lv_flagpoles,sp_pine_plank,sp_sheet_panel,sp_concrete_barrier,sp_glass_pane,lv_pallet,stress_post_stand,blast_cluster"; shift;;
    --no-meshops) MESHOPS=""; shift;;
    --meshops-all) MESHOPS=all; shift;;
    --stills) STILLS=$2; shift 2;;
    --fps) FPS=$2; shift 2;;
    --res) RES=$2; shift 2;;
    --trace) TRACE=1; shift;;
    --nullrhi) RMODE=-nullrhi; STILLS=0; shift;;   # headless functional check (no GPU: e.g. while the user plays); timings meaningless
    --timeout) TO=$2; shift 2;;
    --extra) EXTRA=$2; shift 2;;
    --set) SET=$2; shift 2;;
    --quality) QUALITY=$2; shift 2;;
    --medium) QUALITY=medium; shift;;
    --soak-s) SOAKS=$2; shift 2;;
    --gov-log) GOVLOG=1; shift;;
    --csv) CSVP=1; shift;;
    *) echo "unknown arg $1"; exit 2;;
  esac
done
[ -n "$REPLAY" ] && [ ! -f "$REPLAY" ] && { echo "bench: no shot list $REPLAY -> generating (--regen)"; REPLAY=""; }
# the replay list only holds the wave-2 cases: sets without w2 / all are generated
case ",$SET," in *,w2,*|*,all,*) ;; *) [ "$REPLAY" = "$HERE/shotlist_v1.json" ] && REPLAY="";; esac
case ",$SET," in *,soak,*|*,all,*) [ $TO -lt $((SOAKS + 3000)) ] && TO=$((SOAKS + 3000));; esac
case ",$SET," in *,w3,*|*,all,*|*,sus,*|*,ter,*) [ $TO -lt 3000 ] && TO=3000;; esac
OUT=/mnt/c/Users/confido_employee/ue_shots/destruction/bench/$TAG
OUTW="C:/Users/confido_employee/ue_shots/destruction/bench/$TAG"
mkdir -p "$OUT"
QA=~/.cache/ue_destruction/wave3/qa; mkdir -p $QA
PROJDIR_W=$(dirname "$(echo "$PROJ" | tr '\\' '/')")
echo "bench $TAG: project $PROJ, shots ${REPLAY:-generate}, sets $SET, quality $QUALITY, only '${ONLY}', meshops ${MESHOPS:-off}" | tee "$OUT/bench_cmd.txt"
# code stamp: hash of the destruction sources of the project that is benchmarked
PROJ_WSL=$(echo "$PROJDIR_W" | sed -E 's#^([A-Za-z]):#/mnt/\L\1#')
( cd "$PROJ_WSL/Source/BallisticRangeUE" 2>/dev/null && cat Destruction/*.cpp Destruction/*.h Weapon/BRShotSubsystem.cpp 2>/dev/null | md5sum | cut -c1-12 ) > "$OUT/code_md5.txt"

stop_ours() {   # stop leftover UnrealEditor processes whose command line contains our output dir (never anyone else's)
  powershell.exe -NoProfile -c "Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%'\" | Where-Object { \$_.CommandLine -like '*bench/$TAG*' -or \$_.CommandLine -like '*bench_$TAG*' } | ForEach-Object { Write-Output (\"stopping \" + \$_.ProcessId); Stop-Process -Id \$_.ProcessId -Force }" 2>/dev/null | tr -d '\r'
}

cd /mnt/c/Users/confido_employee
# 1) BR.MeshOps reference checks (-nullrhi automation, ~1-3 min)
if [ -n "$MESHOPS" ]; then
  FILTER="BR.MeshOps.Penetration"; [ "$MESHOPS" = all ] && FILTER="BR.MeshOps"
  BAT=bench_mo_$$.bat
  printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "%s" /Engine/Maps/Entry -ExecCmds="Automation RunTests %s;Quit" -TestExit="Automation Test Queue Empty" -unattended -nullrhi -NoSound -nosplash -nopause -NoLoadStartupPackages -Multiprocess -BRMeshOpsOut=%s/meshops -stdout -FullStdOutLogOutput -abslog=%s/meshops_ue.log -bench_%s\r\n' "$PROJ" "$FILTER" "$OUTW" "$OUTW" "$TAG" > $BAT
  t0=$(date +%s)
  ~/.cache/ue_destruction/heavy.sh 1200 cmd.exe /c $BAT > "$OUT/meshops.log" 2>&1; rc=$?
  rm -f $BAT
  [ $rc = 124 ] && stop_ours
  echo "meshops rc=$rc $(( $(date +%s) - t0 )) s: $(grep -c 'BRMeshOps.Pen PASS' "$OUT/meshops.log") PASS, $(grep -c 'BRMeshOps.Pen FAIL' "$OUT/meshops.log") FAIL"
fi
# 2) the benchmark run (offscreen, no sound, no window)
X=${RES%x*}; Y=${RES#*x}
ARGS="-BRDestTest -BRDestSuite=bench -BRDestOut=$OUTW -BRBenchFps=$FPS -BRBenchStills=$STILLS"
# -RenderOffScreen ignores -ResX/-ResY (it renders at the engine default r.setres 1280x720, BaseWindowsEngine.ini): every bench
# before 2026-11-28 10:00 ran at 1280x720 whatever --res said. RES_FIX=0 keeps that old behaviour for comparisons.
[ "${RES_FIX:-1}" = 1 ] && ARGS="$ARGS -ini:Engine:[SystemSettings]:r.setres=${X}x${Y}w"
[ -n "$REPLAY" ] && ARGS="$ARGS -BRBenchReplay=$(echo "$REPLAY" | sed -E 's#^/mnt/([a-z])/#\U\1:/#')"
[ -n "$ONLY" ] && ARGS="$ARGS -BRBenchOnly=$ONLY"
[ "$TRACE" = 1 ] && ARGS="$ARGS -trace=cpu,frame,bookmark -tracefile=$OUTW/bench.utrace"
ARGS="$ARGS -BRBenchSet=$SET -BRBenchSoakS=$SOAKS"
[ "$GOVLOG" = 1 ] && ARGS="$ARGS -BRPerfLog"
[ "${CSVP:-0}" = 1 ] && ARGS="$ARGS -BRBenchCsv"   # CSV profile of the sustained window -> <project>/Saved/Profiling/CSV/
# quality: pinned through the governor; a build without it (wave-2 code, w3_base) gets console-priority sg.* sets for Medium
HAS_GOV=0; grep -q "BRPERF level" "$PROJ_WSL/Source/BallisticRangeUE/Perf/BRPerfGovernor.cpp" 2>/dev/null && HAS_GOV=1
EXECQ=""
case "$QUALITY" in
  cine) ARGS="$ARGS -BRPerfForce=4";;
  medium) ARGS="$ARGS -BRPerfForce=1"
          [ $HAS_GOV = 0 ] && EXECQ='sg.ShadowQuality 1,sg.GlobalIlluminationQuality 1,sg.ReflectionQuality 1,sg.PostProcessQuality 1,sg.EffectsQuality 1,sg.AntiAliasingQuality 1,sg.ShadingQuality 1,sg.LandscapeQuality 1,sg.ViewDistanceQuality 1,sg.FoliageQuality 1';;
  auto) ARGS="$ARGS -BRPerf=1";;
  *) echo "unknown --quality $QUALITY"; exit 2;;
esac
[ -n "$EXECQ" ] && ARGS="$ARGS -ExecCmds=\"$EXECQ\""
echo "quality $QUALITY (governor in build: $HAS_GOV) $EXECQ" >> "$OUT/bench_cmd.txt"
load_note() {   # other UE processes running = timing noise (CPU / GPU shared); recorded with the run
  powershell.exe -NoProfile -c "\$n=(Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%'\").Count; \$f=[math]::Floor((Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory/1MB); Write-Output (\"ue_processes=\" + \$n + \" free_gb=\" + \$f)" 2>/dev/null | tr -d '\r'
}
BAT=bench_run_$$.bat
printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "%s" /Game/Maps/Range_Main -game %s -unattended -nosound -nosplash -Multiprocess -ResX=%s -ResY=%s %s %s -stdout -FullStdOutLogOutput\r\n' "$PROJ" "${RMODE:--RenderOffScreen}" "$X" "$Y" "$ARGS" "$EXTRA" > $BAT
t0=$(date +%s)
( sleep 90; echo "load during run: $(load_note)" >> "$OUT/bench_cmd.txt" ) &
~/.cache/ue_destruction/heavy.sh $TO cmd.exe /c $BAT > "$OUT/run.log" 2>&1; rc=$?
rm -f $BAT
[ $rc = 124 ] && stop_ours
echo "game rc=$rc wall $(( $(date +%s) - t0 )) s"
grep -aE "BRBENCH (begin|planned|done)|BRDESTTEST timeout|Fatal|Assertion failed|Unhandled Exception" "$OUT/run.log" | head -8
[ -f "$OUT/bench.json" ] || { echo "no bench.json"; exit 1; }
python3 -I $HERE/bench_report.py "$OUT" --tag "$TAG" --history $QA/bench_history.txt
# disk is tight: stills -> JPEG (review_sheet.py reads both)
[ -x ~/ai-video/venv/bin/python ] && ~/ai-video/venv/bin/python -I -c "
import glob,os,sys
from PIL import Image
for f in glob.glob(sys.argv[1]+'/*.png'):
    Image.open(f).convert('RGB').save(f[:-4]+'.jpg',quality=88); os.remove(f)
" "$OUT"
exit $rc
