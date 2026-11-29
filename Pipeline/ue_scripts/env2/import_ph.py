# ENV2: import CC0 Poly Haven models (ue_assets_env2/polyhaven/<id>/<id>.gltf) + packed RGBA leaf textures into
# /Game/Range/Content/Env2/PH/<id>.  Env ENV2_ONLY=<id,...> limits the set.  Run: run.sh gpu import_ph.py
import os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import L, eal, AT, PH, PACKED, ROOT

ONLY = [s for s in os.environ.get("ENV2_ONLY", "").split(",") if s]
MODELS = ["tree_small_02", "grass_medium_02", "nettle_plant", "dandelion_01", "can_rusted", "russian_food_cans_01",
          "plastic_bottle_gallon", "shrub_02", "stone_01", "fir_tree_01", "jacaranda_tree"]


def imp(src, dest, replace=True):
    t = unreal.AssetImportTask()
    t.filename = src; t.destination_path = dest
    t.automated = True; t.save = True; t.replace_existing = replace
    AT.import_asset_tasks([t])
    L("ENV2IMP %s -> %d objects" % (src, len(t.imported_object_paths)))
    return list(t.imported_object_paths)


for mid in MODELS:
    if ONLY and mid not in ONLY:
        continue
    dest = ROOT + "/PH/" + mid
    if eal.does_directory_exist(dest):
        eal.delete_directory(dest)
    objs = imp(PH + "/" + mid + "/" + mid + ".gltf", dest)
    for o in objs:
        a = eal.load_asset(o.split(".")[0])
        if isinstance(a, unreal.Texture2D):
            n = a.get_name()
            if n.endswith("_arm") or "rough" in n or n.endswith("_ao"):
                a.set_editor_property("srgb", False)
                a.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
                eal.save_loaded_asset(a)
        if isinstance(a, unreal.StaticMesh):
            L("ENV2IMP mesh %s tris=%d verts=%d" % (a.get_path_name(), a.get_num_triangles(0), a.get_num_vertices(0)))
# packed RGBA leaf / blade textures (diffuse + alpha)
for f in sorted(os.listdir(PACKED)):
    if not f.endswith(".png"):
        continue
    if ONLY and not any(o in f for o in ONLY):
        continue
    imp(PACKED + "/" + f, ROOT + "/Textures")
    t = eal.load_asset(ROOT + "/Textures/" + f[:-4])
    t.set_editor_property("srgb", True)
    t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
    # keep leaf coverage in the mips (alpha-tested foliage thins out with distance otherwise)
    try:
        t.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_SHARPEN4)
    except Exception as ex:
        L("ENV2IMP mipgen n/a %s" % ex)
    eal.save_loaded_asset(t)
L("ENV2IMP DONE")
