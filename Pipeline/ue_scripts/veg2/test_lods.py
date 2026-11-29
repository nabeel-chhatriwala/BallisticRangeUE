import sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/veg2")
from v2lib import *
sme = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
ESML = unreal.EditorStaticMeshLibrary
D = V2 + "/Test"
for sp in ["fir_a", "broad_a"]:
    src = "/Game/Range/Content/Veg/SM_BR_%s_LOD0" % sp
    for tag, nan, shape in (("nan", True, "NONE"), ("vox", True, "VOXELIZE"), ("pa", True, "PRESERVE_AREA")):
        dst = "%s/SM_T_%s_%s" % (D, sp, tag)
        if eal.does_asset_exist(dst):
            eal.delete_asset(dst)
        sm = eal.duplicate_asset(src, dst)
        ns = sm.get_editor_property("nanite_settings")
        ns.set_editor_property("enabled", nan)
        ns.set_editor_property("shape_preservation", getattr(unreal.NaniteShapePreservation, shape))
        sm.set_editor_property("nanite_settings", ns)
        eal.save_loaded_asset(sm)
        L("TL %s nanite=%s shape=%s tris=%s" % (dst, nan, shape, sm.get_num_nanite_triangles() if hasattr(sm, "get_num_nanite_triangles") else "?"))
    dst = "%s/SM_T_%s_chain" % (D, sp)
    if eal.does_asset_exist(dst):
        eal.delete_asset(dst)
    sm = eal.duplicate_asset(src, dst)
    for i in (1, 2):
        lm = load("/Game/Range/Content/Veg/SM_BR_%s_LOD%d" % (sp, i))
        try:
            r = ESML.set_lod_from_static_mesh(sm, i, lm, 0, True)
            L("TL esml set_lod %s lod%d -> %s nlods=%d" % (sp, i, r, sm.get_num_lods()))
        except Exception as ex:
            L("TL esml err %s" % ex)
        if sm.get_num_lods() <= i:
            try:
                r = sme.set_lod_from_static_mesh(sm, i, lm, 0, True)
                L("TL sme set_lod %s lod%d -> %s nlods=%d" % (sp, i, r, sm.get_num_lods()))
            except Exception as ex:
                L("TL sme err %s" % ex)
    try:
        L("TL screen sizes %s auto=%s" % (sme.get_lod_screen_sizes(sm), sm.is_lod_screen_size_auto_computed()))
    except Exception as ex:
        L("TL ss err %s" % ex)
    eal.save_loaded_asset(sm)
L("TL DONE")
