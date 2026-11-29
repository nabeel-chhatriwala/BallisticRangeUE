#!/bin/bash
# HERO weapons: full UE import (real project, no C++ needed for content): baked guns/optics + scan guns + mesh settings.
#   import_all.sh [ar15,m82,scope_lpvo,scope_lr] [m700,p17]
export PATH=$HOME/tools/bin:$PATH
H=/mnt/c/Users/confido_employee/ue_scripts/hero
BAKED=${1:-ar15,m82,scope_lpvo,scope_lr}; SCAN=${2:-m700,p17}
L=$HOME/.cache/ue_hero/logs; mkdir -p $L
[ "$BAKED" != "-" ] && HERO_IDS=$BAKED WSLENV=HERO_IDS ue-py $H/import_hero.py 2400 > $L/import_baked.log 2>&1 && grep -o "HERO MI.*\|HERO import.*" $L/import_baked.log
[ "$SCAN" != "-" ] && HERO_IDS=$SCAN WSLENV=HERO_IDS ue-py $H/import_scan.py 2400 > $L/import_scan.log 2>&1 && grep -o "HEROSCAN [A-Z].*\|HEROSCAN import.*" $L/import_scan.log
ue-py $H/mesh_settings.py 1400 > $L/mesh_settings.log 2>&1; grep -o "HEROMESH DONE.*" $L/mesh_settings.log
