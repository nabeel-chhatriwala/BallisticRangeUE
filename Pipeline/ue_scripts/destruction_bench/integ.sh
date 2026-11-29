#!/bin/bash
# W3 QA integration preview run: build the REAL tree (everyone's latest saved code) in the QA shadow, then the quick bench
# (wave-2 subset, replayed = comparable with LEAD's w3_base / w3_staticdraw) + the recursion set. Logs one line per run to
# ~/.cache/ue_destruction/wave3/qa/integ_history.txt. Never touches the real tree; a build broken by another area's
# mid-edit file is reported (area = file owner) and not patched.
#   integ.sh <tag> [--quality cine|medium] [--sets "rec"] [--no-quick] [--stills 0|1]
set -u
TAG=${1:?tag}; shift
Q=cine; SETS=rec,cov,ter; QUICK=1; STILLS=1
while [ $# -gt 0 ]; do
  case "$1" in
    --quality) Q=$2; shift 2;;
    --sets) SETS=$2; shift 2;;
    --no-quick) QUICK=0; shift;;
    --stills) STILLS=$2; shift 2;;
    *) echo "unknown $1"; exit 2;;
  esac
done
QA=~/.cache/ue_destruction/wave3/qa
HERE=/mnt/c/Users/confido_employee/ue_scripts/destruction_bench
LOG=$QA/integ_$TAG.log
HIST=$QA/integ_history.txt
owner() {   # file path -> area (CONTRACT.md "WAVE 3" ownership)
  case "$1" in
    *BRDestructionSubsystem*|*BRDestructionClassify*|*BRShotSubsystem*) echo CORE;;
    *BRMeshOps*) echo MATS;;
    *Boom/*) echo BOOM;;
    *TerrainDig/*) echo TERRAIN;;
    *BRCoverage*|*BRStress*|*BRRangeTargets*) echo COVERAGE;;
    *Perf/*|*BRDestructionTest*) echo QA;;
    *) echo LEAD/other;;
  esac
}
echo "== integ $TAG $(date '+%F %T') quality $Q sets $SETS" | tee -a $LOG
# snapshot of what is integrated: per-area newest source mtime
( cd /mnt/c/Users/confido_employee/BallisticRangeUE/Source/BallisticRangeUE && for p in "Destruction/BRDestructionSubsystem*" "Destruction/BRMeshOps*" "Boom/*" "TerrainDig/*" "Destruction/BRCoverage* Destruction/BRStress*" "Perf/* Destruction/BRDestructionTest*"; do
    n=$(ls -t $p 2>/dev/null | head -1); [ -n "$n" ] && echo "  $(owner $n) newest: $n $(date -r $n '+%H:%M')"; done ) | tee -a $LOG
t0=$(date +%s)
if ! $QA/qa_build.sh live > $QA/build_$TAG.log 2>&1; then
  errs=$(grep -aE "error C[0-9]+|error LNK|: error" $QA/build_$TAG.log | grep -v "^.*warning" | head -12)
  areas=$(echo "$errs" | grep -oE "[A-Za-z]+/[A-Za-z_]+\.(cpp|h)" | sort -u | while read f; do echo "$(owner $f):$f"; done | tr '\n' ' ')
  echo "BUILD FAILED ($(( $(date +%s) - t0 )) s): $areas" | tee -a $LOG
  echo "$errs" | cut -c1-300 | tee -a $LOG
  echo "$(date '+%F %T') $TAG BUILD FAILED: $areas" >> $HIST
  exit 3
fi
echo "build ok ($(( $(date +%s) - t0 )) s)" | tee -a $LOG
PROJ='C:\Users\confido_employee\ue_shadow_dest_qa\BallisticRangeUE\BallisticRangeUE.uproject'
L1=""; L2=""
if [ $QUICK = 1 ]; then
  $HERE/bench.sh ${TAG}_q --project "$PROJ" --quick --no-meshops --stills 0 --quality $Q > $QA/bench_${TAG}_q.out 2>&1
  L1=$(grep -a "^BENCH " $QA/bench_${TAG}_q.out | tail -1)
  echo "$L1" | tee -a $LOG
fi
if [ -n "$SETS" ]; then
  $HERE/bench.sh ${TAG}_r --project "$PROJ" --set $SETS --no-meshops --stills $STILLS --quality $Q > $QA/bench_${TAG}_r.out 2>&1
  L2=$(grep -a "^BENCH " $QA/bench_${TAG}_r.out | tail -1)
  grep -aE "^(REC|SUS|TER|COV|SOA) " $QA/bench_${TAG}_r.out | tee -a $LOG
fi
echo "$(date '+%F %T') $TAG quick: ${L1:-n/a} || sets: ${L2:-n/a}" >> $HIST
echo "done $(( $(date +%s) - t0 )) s" | tee -a $LOG
