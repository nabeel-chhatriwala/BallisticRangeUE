#!/bin/bash
# final2.sh: Range_Clutter EMPTY -> bench.sh clt_empty + perf clt_empty, then rebuild the kept FULL config (clutter_cfg.json)
H=/mnt/c/Users/confido_employee/ue_scripts/clutter; HC=/mnt/c/Users/confido_employee/ue_scripts/hillclimb
build() { for t in 1 2 3; do WAITN=3 CARGS="$1" $H/run.sh cpu build_clutter.py 3000 "CLT " | grep -a "CLT instances\|CLT decals\|CLT saved"; grep -aq "CLT saved .* ok=True" ~/.cache/ue_hc_clutter/logs/build_clutter.log && return 0; done; return 1; }
build '{"layers":[],"shoot":false}' || exit 1
$HC/bench.sh clt_empty --log CLUTTER "control: Range_Clutter EMPTY (same grade as clt_after)" 2>&1 | tail -12
$H/perf.sh clt_empty 2>&1 | tail -32
build '{"shoot":false}'
