#!/bin/bash
# W9 MHGEN: publish finished faces into the real project (game must be off):
#   copy content -> mh_faces.json -> MHGORE face materials (mh_skin.json) -> MHCLOTH body tint MIs (clothing.json stays
#   disabled) -> load check in the real project on the mhgen shadow.     finalize.sh v1 v2 ...
set -u
cd /mnt/c/Users/confido_employee/ue_scripts/mh
R=/mnt/c/Users/confido_employee/BallisticRangeUE
if ~/tools/bin/br-job status | head -1 | grep -q "user game: on"; then echo "user game ON - stop"; exit 3; fi
./copy_to_real.sh "$@" Common || exit 1
python3 tools/gen_mh_faces.py --test m01h --use-test-for-all 0 $(for v in m01h f01h f03h m04h m02 f02 m03; do [ -f out/inspect_$v.json ] && echo $v; done)
DEST=$R/Config/BRData/Human ~/.cache/ue_destruction/wave9/mhgore/run_convert.sh 2>&1 | tail -8
# MHCLOTH body-skin tint MIs (Tint x bodyTintLinear), run on the mhgen shadow (Content = real Content)
SYNC_ONLY=1 ~/.cache/ue_destruction/shadow_build.sh mhgen > /dev/null 2>&1
S=/mnt/c/Users/confido_employee/ue_shadow_dest_mhgen
for job in "cloth/build_skin_mh.py:cloth_tint" "mh/verify_real.py:verify"; do
  py=${job%%:*}; nm=${job##*:}
  printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "C:\\Users\\confido_employee\\ue_shadow_dest_mhgen\\BallisticRangeUE\\BallisticRangeUE.uproject" -run=pythonscript -script="C:\\Users\\confido_employee\\ue_scripts\\%s" -unattended -nullrhi -nosplash -abslog="C:\\Users\\confido_employee\\ue_scripts\\mh\\logs\\%s.log" -brjob_mhgen_%s\r\n' "${py//\//\\\\}" "$nm" "$nm" > $S/$nm.bat
  (cd $S && ~/tools/bin/br-job run --kind headless --area mhgen --name $nm --timeout 1800 --tag brjob_mhgen_$nm -- cmd.exe /c $nm.bat < /dev/null > /dev/null 2>&1)
  echo "$nm rc=$?"
done
python3 /mnt/c/Users/confido_employee/ue_scripts/cloth/gen_clothing_json.py $R/Config/BRData/Human/clothing.json 0 && echo "clothing.json regenerated (enabled=false)"
python3 -c "
import json; d=json.load(open('$R/Config/BRData/Human/mh_faces.json')); print('mh_faces enabled', d['enabled'], 'useTestForAll', d['useTestForAll'], sorted(d['variants']))
v=json.load(open('out/verify_real.json')); print({k: (len(r['missing']), r.get('lods'), r.get('chain_ref',{}).get('head')) for k,r in v.items()})"
