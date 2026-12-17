#!/bin/bash
# W14 ACADEMY chain: after aca_parts (parts+structures+campus+veg+clutter) -> terrain (gpu) -> capture (gpu)
D=/mnt/c/Users/confido_employee/ue_scripts/maps/academy; cd $D
while ~/tools/bin/br-job status | grep -E "aca_parts " | grep -qE "queued|running"; do sleep 30; done
echo "parts finished $(date)"
TO=3600 ./run_ue.sh gpu terrain build_terrain_assets.py build_levels.py build_light.py
cat > data/capture_args.json <<'J'
{"shots": [{"light": "midday", "views": ["r0_fwd", "r0_back", "shed_close", "tower", "kd_lane", "kd_board_100", "bunker", "mast", "pen_hulk", "p1_close", "p1_booth", "p1_bays", "armoury", "p5_fwd", "village", "pad_aerial", "campus_aerial", "aerial_s", "aerial_n", "aerial_ridge"]}], "res": [1280, 720], "frames": 32, "tag": "_t1", "out": "C:/Users/confido_employee/ue_shots/w14academy"}
J
TO=3600 ./run_ue.sh gpu cap1 capture.py
echo "CHAIN1_DONE $(date)"
