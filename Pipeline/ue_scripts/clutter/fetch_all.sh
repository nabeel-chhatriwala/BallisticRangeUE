#!/bin/bash
# CLUTTER: fetch the CC0 Poly Haven models used for the clutter pass (1k textures for small props, 2k for rocks)
cd /mnt/c/Users/confido_employee/ue_scripts/clutter
P="python3 fetch.py phmodel"
for a in namaqualand_stones_01 namaqualand_rocks_01 sand_rocks_small_01 rock_09; do $P $a 2k; done
for a in bark_debris_01 dry_branches_medium_01 dead_quiver_branch_01 tree_stump_01 wooden_crate_01 wooden_military_crate plastic_jerrycan \
         metal_jerrycan garden_gloves_01 rubber_boots compost_bag_02 rusted_wheel_rim_01 multi_cleaner_5_litre small_oil_can_01 \
         spray_paint_bottles_02 modular_electric_cables crowbar_01 watering_can_metal_01 medical_tape concrete_road_barrier plastic_crate_03 \
         pipe_wrench modular_pipes cleaner_tin_01 old_gas_mask; do $P $a 1k; done
du -sh /mnt/c/Users/confido_employee/ue_assets_clutter/dl
