# CLUTTER shared UE helpers (hill-climb density / ground / wear pass). Content root /Game/Range/Clutter.
import json, math, os, sys, time, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/range")
import brlib
L = unreal.log
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
HERE = "C:/Users/confido_employee/ue_scripts/clutter"
DL = "C:/Users/confido_employee/ue_assets_clutter/dl"
ROOT = "/Game/Range/Clutter"
PHR = ROOT + "/PH"
MIF = ROOT + "/MI"
M_PBR = "/Game/Range/Materials/M_BR_PBR"
V = unreal.Vector
SUB = unreal.StaticMeshEditorSubsystem()


def args():
    p = HERE + "/_args.json"
    try:
        return json.load(open(p)) if os.path.exists(p) else {}
    except Exception:
        return {}


def g2u(x, y, z):
    return V(-z * 100.0, x * 100.0, y * 100.0)


def load(p):
    return eal.load_asset(p) if eal.does_asset_exist(p) else None


def save(a, tries=30, wait=15.0):
    for i in range(tries):
        if eal.save_loaded_asset(a, False):
            return True
        L("CLT save retry %d %s" % (i, a.get_path_name())); time.sleep(wait)
    L("CLT SAVE FAILED %s" % a.get_path_name())
    return False


def imp(src, dest, replace=True, name=None):
    t = unreal.AssetImportTask()
    t.filename = src; t.destination_path = dest
    if name:
        t.destination_name = name
    t.automated = True; t.save = True; t.replace_existing = replace
    AT.import_asset_tasks([t])
    L("CLTIMP %s -> %d objects" % (src, len(t.imported_object_paths)))
    return [p.split(".")[0] for p in t.imported_object_paths]


def make_mi(name, parent, scalars=None, vectors=None, textures=None, folder=MIF, **kw):
    return brlib.make_mi(name, parent, scalars, vectors, textures, folder=folder, **kw)


def mi_from_gltf(src, name, tint=(1, 1, 1)):
    tex, sc, vv, parent = brlib.gltf_params(src)
    base = vv.get("BaseColorFactor")
    bc = [base.r * tint[0], base.g * tint[1], base.b * tint[2], 1.0] if base else [tint[0], tint[1], tint[2], 1.0]
    scal = {"UseBaseTex": 1.0 if tex.get("BaseColorTexture") else 0.0,
            "UseARM": 1.0 if tex.get("MetallicRoughnessTexture") else 0.0,
            "Roughness": sc.get("RoughnessFactor", 1.0), "Metallic": sc.get("MetallicFactor", 1.0),
            "NormalStrength": 1.0 if tex.get("NormalTexture") else 0.0, "AOStrength": 1.0}
    texs = {"BaseColorTex": tex.get("BaseColorTexture"), "ARMTex": tex.get("MetallicRoughnessTexture"), "NormalTex": tex.get("NormalTexture")}
    t = tex.get("MetallicRoughnessTexture")
    if t and t.get_editor_property("srgb"):
        t.set_editor_property("srgb", False)
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
        save(t)
    blend = None; two = None
    if "Mask" in parent or "Blend" in parent:
        blend = unreal.BlendMode.BLEND_MASKED; scal["UseAlpha"] = 1.0; two = True
    return make_mi(name, M_PBR, scal, {"BaseTint": bc}, texs, blend=blend, two_sided=two)


def mesh_settings(m, nanite=True):
    bs = SUB.get_lod_build_settings(m, 0)
    for k, v in (("recompute_normals", False), ("recompute_tangents", True), ("use_mikk_t_space", True), ("use_full_precision_u_vs", True),
                 ("generate_lightmap_u_vs", False)):
        bs.set_editor_property(k, v)
    SUB.set_lod_build_settings(m, 0, bs)
    ns = m.get_editor_property("nanite_settings"); ns.enabled = nanite
    SUB.set_nanite_settings(m, ns, True)
    m.modify()
    save(m)


def meshes_in(folder):
    out = []
    for a in eal.list_assets(folder, recursive=True, include_folder=False):
        if "/StaticMeshes/" in a:
            o = eal.load_asset(a.split(".")[0])
            if isinstance(o, unreal.StaticMesh):
                out.append(o)
    return out


def bbox(m):
    b = m.get_bounding_box()
    return b.min, b.max, V(b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z)
