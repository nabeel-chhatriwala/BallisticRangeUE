#!/bin/bash
# Weapons agent pipeline. Steps (default all): content shadow test game game2
#   content : ue-py-gpu ../weapons2/build_content2.py (round 2: hero gun / arms / skin masters + MIs, FX particle + decal
#             materials, scope lens UI material, sfx + per-gun foley + ambience imports) -- real project.
#             (build_weapon_content.py = round 1: still builds M_BR_FX_Flash / M_BR_FX_Dust / M_BR_ImpactDecal / M_BR_ScopeMask,
#             but its M_BR_Gun graph is superseded: do not run it after build_content2.py, or re-run build_content2.py after.)
#   shadow  : compile the module in the shadow copy (works while the editor holds the real DLL)
#   test    : headless checks on the shadow build (targets, zeroed shots, swing, viewmodel stills -> ue_shots/weapons/vm_*.png)
#   game    : scripted offscreen -game session on the shadow build (-> ue_shots/weapons/game_*.png)
#   game2   : round-2 session -BRWeaponAutotest2 (bolt work, reloads, flash, brass, impacts, lens scope -> ue_shots/weapons2/g2_*.png)
#   stills  : offscreen viewmodel / FX stills (weapons2/vm_stills.py + fx_stills.py, configs stills_cfg.json / fx_cfg.json)
# Real module: close the editor, then ~/tools/bin/ue-build
set -e
H=/mnt/c/Users/confido_employee/ue_scripts/weapons
STEPS=${*:-content shadow test game game2}
for s in $STEPS; do
  case $s in
    content) BRW_ONLY= WSLENV=BRW_ONLY ~/tools/bin/ue-py-gpu $H/../weapons2/build_content2.py 2400 | grep -o "BRW2 .*" | tail -5 ;;
    shadow) $H/shadow_build.sh | grep -E "error|Result" ;;
    test) $H/shadow_py.sh $H/test_weapons.py 2400 | grep -o "BRWTEST.*" | cut -c1-220 ;;
    game) $H/shadow_game.sh | grep -o "LogBRShot: #.*\|BRAUTO done" | cut -c1-220 ;;
    game2) $H/../weapons2/shadow_game2.sh | grep -o "BRAUTO2 screenshot [0-9a-z_]*\|LogBRShot: #.*\|BRAUTO done" | cut -c1-200 ;;
    stills) $H/shadow_py.sh $H/../weapons2/vm_stills.py 2400 | grep -o "BRWS.*"; $H/shadow_py.sh $H/../weapons2/fx_stills.py 1500 | grep -o "BRWFX.*" ;;
  esac
done
