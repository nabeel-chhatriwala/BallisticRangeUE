import unreal, sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/range")
from brlib import *
L("VT2 enum %s" % [e for e in dir(unreal.NaniteShapePreservation) if e.isupper()] if hasattr(unreal, "NaniteShapePreservation") else "VT2 no enum")
for sp in ["fir_a", "pine_a", "broad_a", "broad_b", "shrub_a", "sapling"]:
    for tag, mode in (("PA", "PRESERVE_AREA"), ("VX", "VOXELIZE")):
        dst = "/Game/Range/Content/Test/SM_BR_%s_%s" % (sp, tag)
        if eal.does_asset_exist(dst):
            eal.delete_asset(dst)
        sm = eal.duplicate_asset("/Game/Range/Content/Veg/SM_BR_%s" % sp, dst)
        ns = sm.get_editor_property("nanite_settings")
        try:
            ns.set_editor_property("shape_preservation", getattr(unreal.NaniteShapePreservation, mode))
        except Exception as ex:
            L("VT2 shape err %s" % ex)
            if tag == "PA":
                ns.set_editor_property("b_preserve_area", True)
        sm.set_editor_property("nanite_settings", ns)
        eal.save_loaded_asset(sm)
        L("VT2 %s %s" % (dst, sm.get_editor_property("nanite_settings").get_editor_property("shape_preservation")))
