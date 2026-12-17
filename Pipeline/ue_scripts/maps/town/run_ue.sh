#!/bin/bash
# W14 TOWN: run one UE editor python step through br-job.  run_ue.sh <cpu|gpu> <script.py> [log name] [timeout s]
D=/mnt/c/Users/confido_employee/ue_scripts/maps/town
LOGS=~/.cache/ue_destruction/wave14/town/logs; mkdir -p $LOGS
kind=$1; s=$2; name=${3:-$(basename $s .py)}; to=${4:-3000}
if [ $kind = gpu ]; then tool=ue-py-gpu; jk=render; est=14; else tool=ue-py; jk=headless; est=8; fi
~/tools/bin/br-job run --kind $jk --area town --name town_$name --est $est -- ~/tools/bin/$tool $D/$s $to > $LOGS/$name.log 2>&1
rc=$?
echo "$name rc=$rc log $LOGS/$name.log"
grep -hE "TOWN|Error:|error:|Traceback|Exception" $LOGS/$name.log | grep -v "Failed to load '\|LogShaderCompilers: Display" | tail -${TAILN:-30}
exit $rc
