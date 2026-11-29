# ENV2: Range_Veg near/mid tree band -> full-detail Nanite Poly Haven trees.  For each species in SWAP: the LOD0 HISM gets the Nanite
# mesh (cull 0..END cm, WPO only inside WPO_D), the classic LOD1 HISM is hidden, the far Nanite LOD2 band (>230 m) stays.
# Meshes get a minimum Nanite residency (whole mesh resident: no streaming pop-in, and offscreen stills see full detail).
# ENV2_TREES_OFF=1 restores the classic LOD0/LOD1 bands.   run.sh cpu integrate_trees.py
import os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *
OFF = os.environ.get("ENV2_TREES_OFF", "0") == "1"
SUF = {"fir_b": "_v2"}
SWAP = {s: ROOT + "/Trees/SM_Env2_" + s + SUF.get(s, "") for s in os.environ.get("ENV2_SWAP", "broad_b,broad_a,fir_a,fir_b").split(",") if eal.does_asset_exist(ROOT + "/Trees/SM_Env2_" + s + SUF.get(s, ""))}
END, WPO_D, RES_KB = 25000, 2500, 80000
for sp, mp in SWAP.items():
    sm = load(mp)
    ns = sm.get_editor_property("nanite_settings")
    ns.set_editor_property("target_minimum_residency_in_kb", RES_KB)
    sm.set_editor_property("nanite_settings", ns)
    save(sm)
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Veg")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    lab = a.get_actor_label()
    if not lab.startswith("Veg_") or lab[4:] not in SWAP:
        continue
    sp = lab[4:]
    for c in a.get_components_by_class(unreal.HierarchicalInstancedStaticMeshComponent):
        nm = c.static_mesh.get_name() if c.static_mesh else ""
        if nm.endswith("LOD0") or nm.startswith("SM_Env2_"):
            if OFF:
                c.set_static_mesh(load("/Game/Range/Content/Veg/SM_BR_%s_LOD0" % sp))   # (re-run build_veg2.py for its band MIs)
                c.set_editor_property("instance_end_cull_distance", 8000)
            else:
                L("ENV2TI %s old overrides %s" % (lab, [m.get_name() if m else None for m in c.get_editor_property("override_materials")]))
                c.set_editor_property("override_materials", [])     # VEG2 band MIs would put the old leaf atlas on the new UVs
                c.set_static_mesh(load(SWAP[sp]))
                c.set_editor_property("instance_start_cull_distance", 0)
                c.set_editor_property("instance_end_cull_distance", END)
                c.set_editor_property("evaluate_world_position_offset", True)
                c.set_editor_property("world_position_offset_disable_distance", WPO_D)
            L("ENV2TI %s LOD0 comp -> %s n=%d" % (lab, c.static_mesh.get_name(), c.get_instance_count()))
        elif nm.endswith("LOD1"):
            c.set_visibility(OFF)
            c.set_hidden_in_game(not OFF)
            L("ENV2TI %s LOD1 visible=%s" % (lab, OFF))
ok = False
for i in range(20):
    ok = unreal.EditorLoadingAndSavingUtils.save_map(world, "/Game/Maps/Range_Veg")
    if ok: break
    import time; L("ENV2TI save retry %d" % i); time.sleep(15)
L("ENV2TI saved ok=%s" % ok)
