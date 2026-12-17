# W14 LAKE: shared helpers for the Campaign_Lake UE editor scripts (ue-py / ue-py-gpu).
import json, math, os, sys, unreal

HERE = "C:/Users/confido_employee/ue_scripts/maps/lake"
DATA = HERE + "/data"
sys.path.insert(0, HERE)
import layout as Lo   # noqa: E402

L = unreal.log
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
MP = unreal.MaterialProperty
V = unreal.Vector
R = unreal.Rotator
LAKE = "/Game/BRMaps/Lake"
TERR = LAKE + "/Terrain"
MAPS = "/Game/Maps/Campaign/Lake"
PERSIST = MAPS + "/Campaign_Lake"
SUB = {k: MAPS + "/Lake_" + k for k in ("Terrain", "Structures", "Veg", "Clutter", "Light_afternoon")}


def load(p):
    return eal.load_asset(p) if eal.does_asset_exist(p) else None


def save(a):
    for i in range(6):
        try:
            if eal.save_loaded_asset(a, False):
                return True
        except Exception as ex:
            L("LAKE save retry %s: %s" % (a.get_path_name(), ex))
        import time
        time.sleep(2.0)
    unreal.log_error("LAKE save FAILED %s" % a.get_path_name())
    return False


def ensure_dir(p):
    if not eal.does_directory_exist(p):
        eal.make_directory(p)


def import_tex(src, dest, name, srgb, data=True):
    t = unreal.AssetImportTask()
    t.filename = src; t.destination_path = dest; t.destination_name = name
    t.automated = True; t.save = False; t.replace_existing = True
    AT.import_asset_tasks([t])
    tx = unreal.load_asset(dest + "/" + name)
    tx.set_editor_property("srgb", srgb)
    if data:
        tx.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
        tx.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
        tx.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
        tx.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
        tx.set_editor_property("never_stream", True)
    return tx


def meta():
    return json.load(open(DATA + "/meta.json"))


def material_expressions(m):
    if hasattr(MEL, "get_material_expressions"):
        return list(MEL.get_material_expressions(m))
    try:
        return list(m.get_editor_property("expressions"))
    except Exception as ex:
        L("LAKE expressions: %s" % ex)
    return []


def label(a, name, folder):
    a.set_actor_label(name)
    a.set_folder_path(folder)
    return a


def yaw_rot(yaw_deg):
    return R(0.0, 0.0, yaw_deg)   # unreal.Rotator(roll, pitch, yaw)
