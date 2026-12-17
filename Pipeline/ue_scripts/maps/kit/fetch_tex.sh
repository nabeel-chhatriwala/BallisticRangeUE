#!/bin/bash
# W14 KIT: all texture sets of the shared materials (idempotent)
F="python3 -P /mnt/c/Users/confido_employee/ue_scripts/maps/kit/fetch.py"
for id in white_stucco_02 painted_plaster_wall damaged_plaster sandstone_blocks_04 white_sandstone_blocks_02 roof_slates_02 \
          granite_tile cobblestone_square concrete_wall_008 distressed_painted_planks metal_plate painted_metal_shutter \
          green_metal_rust corrugated_iron wood_shutter; do $F phtex $id 2k || echo "FAIL $id"; done
for id in Bricks101 RoofingTiles006 RoofingTiles012A Asphalt031 Road007 Concrete031 Leaking012A Leaking014A Leaking016B Leaking018A \
          RoadLines019A ManholeCover011 AsphaltDamageSet001; do $F acg $id 2K || echo "FAIL $id"; done
du -sh /mnt/c/Users/confido_employee/ue_assets_w14/kit
