#!/bin/bash
# W14 ACADEMY: run UE editor python steps (one editor session) through br-job.
#   run_ue.sh <cpu|gpu> <name> <script.py> [script2.py ...]      (scripts relative to ue/)   env: TO (timeout s), EST (GB)
D=/mnt/c/Users/confido_employee/ue_scripts/maps/academy
WD=C:/Users/confido_employee/ue_scripts/maps/academy
LOGS=~/.cache/ue_destruction/wave14/academy/logs; mkdir -p $LOGS
kind=$1; name=$2; shift 2
drv=$D/data/_drv_$name.py
{
  echo "import sys, traceback, unreal"
  echo "sys.path.insert(0, '$WD/ue'); sys.path.insert(0, '$WD')"
  for s in "$@"; do
    echo "unreal.log('ACA STEP $s')"
    echo "try:"
    echo "    exec(compile(open('$WD/ue/$s').read(), '$WD/ue/$s', 'exec'), {'__name__': '__main__'})"
    echo "except Exception:"
    echo "    unreal.log_error('ACA STEP FAILED $s: ' + traceback.format_exc().replace(chr(10), ' | '))"
    echo "    raise"
  done
} > $drv
if [ $kind = gpu ]; then tool=ue-py-gpu; jk=render; est=${EST:-14}; else tool=ue-py; jk=headless; est=${EST:-8}; fi
~/tools/bin/br-job run --kind $jk --area academy --name aca_$name --est $est -- ~/tools/bin/$tool $D/data/_drv_$name.py ${TO:-3000} > $LOGS/$name.log 2>&1
rc=$?
echo "$name rc=$rc log $LOGS/$name.log"
grep -hE "ACA|Error:|error:|Traceback|Exception" $LOGS/$name.log | grep -v "Failed to load '\|LogShaderCompilers: Display" | tail -${TAILN:-40}
exit $rc
