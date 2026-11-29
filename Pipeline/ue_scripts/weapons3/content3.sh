#!/bin/bash
# Round 3 content (real project): ue_scripts/weapons3/content3.sh [mpc,mat,arms,scope]  (comma list -> BRW_ONLY of build_content2.py)
# mpc   : /Game/BRWeapons/Materials/MPC_BR_Viewmodel (viewmodel ambient floor / sky reflection params, set by the character)
# mat   : M_BR_Gun (+ vm fill emissive) + all MI_Gun_*      arms: M_BR_Arms / M_BR_Skin (+ vm fill) + MI_Arms_*
# scope : M_BR_ScopeLens (round-3 lens: sharpen / tone / CA / glare / reticles / eyepiece housing)
ONLY=${1:-mpc,mat,arms,scope}
export PATH=$HOME/tools/bin:$PATH
BRW_ONLY=$ONLY WSLENV=BRW_ONLY ue-py-gpu /mnt/c/Users/confido_employee/ue_scripts/weapons2/build_content2.py 2400 | grep -o "BRW2 .*\|Error.*\|error.*" | grep -v "^error: 0" | tail -40
