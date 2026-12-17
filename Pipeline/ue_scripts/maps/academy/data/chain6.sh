#!/bin/bash
D=/mnt/c/Users/confido_employee/ue_scripts/maps/academy; cd $D
TO=1800 EST=6 ./run_ue.sh cpu struct3 build_structures.py build_light.py
cp data/capture_args_t4.json data/capture_args.json
TO=3600 ./run_ue.sh gpu cap4 capture.py
echo "CHAIN6_DONE $(date)"
