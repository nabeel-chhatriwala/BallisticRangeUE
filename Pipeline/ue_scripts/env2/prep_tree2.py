# ENV2: SM_Env2_broad_b = full Poly Haven tree_small_02 (Nanite) at the size of the Godot broad_b LOD meshes (build scale), for the
# Range_Veg broad_b near/mid band.   run.sh cpu prep_tree2.py
import sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *
ses = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem) or unreal.EditorStaticMeshLibrary
for sp, src in (("broad_b", "SM_Env2_tree_small_02"),):
    ref = load("/Game/Range/Content/Veg/SM_BR_%s_LOD0" % sp)
    rb = ref.get_bounding_box()
    dst = ROOT + "/Trees/SM_Env2_" + sp
    if eal.does_asset_exist(dst):
        eal.delete_asset(dst)
    sm = eal.duplicate_asset(ROOT + "/Trees/" + src, dst)
    b = sm.get_bounding_box()
    k = (rb.max.z - rb.min.z) / (b.max.z - b.min.z)
    bs = ses.get_lod_build_settings(sm, 0)
    bs.set_editor_property("build_scale3d", unreal.Vector(k, k, k))
    ses.set_lod_build_settings(sm, 0, bs)
    ns = sm.get_editor_property("nanite_settings")
    ns.set_editor_property("enabled", True)
    ns.set_editor_property("shape_preservation", unreal.NaniteShapePreservation.VOXELIZE)
    sm.set_editor_property("nanite_settings", ns)
    save(sm)
    b2 = sm.get_bounding_box()
    L("ENV2TR2 %s scale %.3f ref bounds %s..%s new %s..%s" % (dst, k, rb.min, rb.max, b2.min, b2.max))
