# Import the Godot dump meshes (dump/*.glb) + generated textures (tex/*.png) and fix texture settings of the
# Godot texture sets used by the range materials (ARM linear, *_nor_gl green flip).  Run: ue-py import_dump.py
import os, unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
HERE = "C:/Users/confido_employee/ue_scripts/range"
at = unreal.AssetToolsHelpers.get_asset_tools()
ONLY = os.environ.get("BR_IMPORT_ONLY", "")


def imp(src, dest):
    t = unreal.AssetImportTask()
    t.filename = src; t.destination_path = dest
    t.automated = True; t.save = True; t.replace_existing = True
    at.import_asset_tasks([t])
    L("BRIMP %s -> %d objects" % (src, len(t.imported_object_paths)))
    return t.imported_object_paths


for f in sorted(os.listdir(HERE + "/dump")):
    if f.endswith(".glb") and (not ONLY or ONLY in f):
        name = f[:-4]
        if name == "proc_GroundDetail":
            continue
        dest = "/Game/Range/Content/Dump/" + name
        if eal.does_directory_exist(dest):
            eal.delete_directory(dest)          # node names shift between dumps: never leave stale meshes behind
        imp(HERE + "/dump/" + f, dest)
for f in sorted(os.listdir(HERE + "/tex")):
    if f.endswith(".png"):
        imp(HERE + "/tex/" + f, "/Game/Range/Content/Textures")
        if f.endswith("_ARM.png"):
            t = eal.load_asset("/Game/Range/Content/Textures/" + f[:-4])
            t.set_editor_property("srgb", False)
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
            eal.save_loaded_asset(t)


# ground scatter / cover textures: the glb files reference them externally, so the bulk glTF import skipped them
GR = "C:/Users/confido_employee/BallisticRange/range/models/ground"
for sub in ("scatter", "cover"):
    for f in sorted(os.listdir(GR + "/" + sub)):
        if not (f.endswith(".png") or f.endswith(".jpg")):
            continue
        dest = "/Game/Range/Content/Textures/ground/" + sub
        nm = os.path.splitext(f)[0]
        if not eal.does_asset_exist(dest + "/" + nm):
            imp(GR + "/" + sub + "/" + f, dest)
        t = eal.load_asset(dest + "/" + nm)
        if t is None:
            continue
        if nm.endswith("_orm"):
            t.set_editor_property("srgb", False)
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
        elif nm.endswith("_normal") or nm.endswith("_nrm"):
            t.set_editor_property("srgb", False)
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
            t.set_editor_property("flip_green_channel", True)      # Godot / OpenGL convention
        eal.save_loaded_asset(t)


def fix_tex(path, kind):
    t = eal.load_asset(path)
    if not t:
        L("BRIMP missing tex %s" % path); return
    if kind == "arm":
        t.set_editor_property("srgb", False)
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    elif kind == "nor_gl":
        t.set_editor_property("srgb", False)
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        t.set_editor_property("flip_green_channel", True)
    eal.save_loaded_asset(t)


# Godot-side texture sets (imported as plain PNGs, so no glTF conventions applied)
for a in eal.list_assets("/Game/Imported/Textures", recursive=True, include_folder=False):
    p = a.split(".")[0]
    n = p.split("/")[-1]
    if n.endswith("_arm"):
        fix_tex(p, "arm")
    elif n.endswith("_nor_gl"):
        fix_tex(p, "nor_gl")
# veg textures that came with the gltf files but are Poly Haven *_arm / *_nor_gl (gltf importer already handled
# normals referenced as normalTexture; check flags anyway)
for a in eal.list_assets("/Game/Imported/Range/Models", recursive=True, include_folder=False):
    if "/Textures/" not in a:
        continue
    p = a.split(".")[0]; n = p.split("/")[-1]
    t = None
    if n.endswith("_arm") or n.endswith("_orm") or "metallic" in n or n.endswith("_rough"):
        t = eal.load_asset(p)
        if t.get_editor_property("srgb"):
            t.set_editor_property("srgb", False); eal.save_loaded_asset(t); L("BRIMP linearised %s" % p)
L("BRIMP DONE")
