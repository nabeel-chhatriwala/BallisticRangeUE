#!/bin/bash
D=/mnt/c/Users/confido_employee/ue_scripts/maps/academy; cd $D
TO=3600 EST=14 ./run_ue.sh gpu rebuild2 build_terrain_assets.py build_levels.py build_structures.py build_veg.py build_light.py
cp data/capture_args_t3.json data/capture_args.json
TO=3600 ./run_ue.sh gpu cap3 capture.py
echo "CHAIN5_DONE $(date)"
