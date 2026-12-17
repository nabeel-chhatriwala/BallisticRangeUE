#!/bin/bash
D=/mnt/c/Users/confido_employee/ue_scripts/maps/academy; cd $D
TO=1800 EST=6 ./run_ue.sh cpu struct2 build_structures.py
cp data/capture_args_t2.json data/capture_args.json
TO=3600 ./run_ue.sh gpu cap2 capture.py
echo "CHAIN4_DONE $(date)"
