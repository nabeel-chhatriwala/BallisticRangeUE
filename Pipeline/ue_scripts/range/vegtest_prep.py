# Test assets: SM_BR_<id>_NN = non-Nanite copy of the species mesh with lod1/lod2 attached (tests set_lod_from_static_mesh).
import unreal, sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/range")
from brlib import *
ESML = unreal.EditorStaticMeshLibrary
for sp in ["fir_a", "pine_a", "broad_a", "broad_b", "shrub_a", "sapling"]:
    src = "/Game/Range/Content/Veg/SM_BR_%s" % sp
    dst = "/Game/Range/Content/Test/SM_BR_%s_NN" % sp
    if eal.does_asset_exist(dst):
        eal.delete_asset(dst)
    sm = eal.duplicate_asset(src, dst)
    ns = sm.get_editor_property("nanite_settings"); ns.set_editor_property("enabled", False); sm.set_editor_property("nanite_settings", ns)
    for i in (1, 2):
        lp = list(list_meshes("/Game/Imported/Range/Models/veg/%s_lod%d" % (sp, i)).values())[0]
        r1 = ESML.set_lod_from_static_mesh(sm, i, load(lp), 0, False)
        L("VT %s lod%d reuse=False -> %s (lods now %d)" % (sp, i, r1, sm.get_num_lods()))
    eal.save_loaded_asset(sm)
L("VT nanite fields %s" % [f for f in dir(unreal.MeshNaniteSettings) if not f.startswith("_")])
L("VT DONE")
