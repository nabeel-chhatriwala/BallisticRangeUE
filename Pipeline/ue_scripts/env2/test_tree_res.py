import sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *
for name, pres in (("SM_T_vox_res", "VOXELIZE"), ("SM_T_none_res", "NONE")):
    dst = ROOT + "/Test/" + name
    if eal.does_asset_exist(dst):
        eal.delete_asset(dst)
    sm = eal.duplicate_asset(ROOT + "/Trees/SM_Env2_tree_small_02", dst)
    ns = sm.get_editor_property("nanite_settings")
    ns.set_editor_property("enabled", True)
    ns.set_editor_property("shape_preservation", getattr(unreal.NaniteShapePreservation, pres))
    ns.set_editor_property("target_minimum_residency_in_kb", 400000)
    sm.set_editor_property("nanite_settings", ns)
    save(sm)
    L("ENV2TT %s" % dst)
