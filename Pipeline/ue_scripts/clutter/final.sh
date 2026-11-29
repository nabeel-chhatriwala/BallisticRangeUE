#!/bin/bash
# final.sh <layers json> <knobs json> : same-grade before/after for the report:
#   1) Range_Clutter built EMPTY -> grade harness bench.sh (8 shots) "clt_before" + -game perf "clt_off"
#   2) Range_Clutter built FULL  -> bench.sh "clt_after" + perf "clt_on"
LAY=$1; KN=${2:-{\}}
H=/mnt/c/Users/confido_employee/ue_scripts/clutter; HC=/mnt/c/Users/confido_employee/ue_scripts/hillclimb
build() { for t in 1 2 3; do WAITN=3 CARGS="{\"layers\":$1,\"knobs\":$KN,\"shoot\":false}" $H/run.sh cpu build_clutter.py 3000 "CLT " | grep -a "CLT instances\|CLT decals\|CLT saved"; grep -aq "CLT saved .* ok=True" ~/.cache/ue_hc_clutter/logs/build_clutter.log && return 0; done; return 1; }
build '[]' || exit 1
$HC/bench.sh clt_before 2>&1 | tail -12
$H/perf.sh clt_off 2>&1 | tail -30
build "$LAY" || exit 1
$HC/bench.sh clt_after --log CLUTTER "Range_Clutter full ($LAY $KN) vs clt_before (empty) same grade" 2>&1 | tail -12
$H/perf.sh clt_on 2>&1 | tail -30
