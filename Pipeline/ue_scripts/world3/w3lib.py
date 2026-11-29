# WORLD3 shared UE helpers
import json, os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/range")
import brlib
L = unreal.log
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
HERE = "C:/Users/confido_employee/ue_scripts/world3"
HERO = "/Game/Range/Hero"
HMAT = HERO + "/Materials"
HMI = HERO + "/MI"
M_PBR = "/Game/Range/Materials/M_BR_PBR"
SWAPS = HERE + "/swaps.json"          # every Range_Structures change (for revert_swaps.py)


def imp(src, dest, replace=True, save=True, name=None):
    t = unreal.AssetImportTask()
    t.filename = src; t.destination_path = dest
    if name:
        t.destination_name = name
    t.automated = True; t.save = save; t.replace_existing = replace
    AT.import_asset_tasks([t])
    L("W3IMP %s -> %d objects" % (src, len(t.imported_object_paths)))
    return [p.split(".")[0] for p in t.imported_object_paths]


def new_mat(path):
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    d, n = path.rsplit("/", 1)
    return AT.create_asset(n, d, unreal.Material, unreal.MaterialFactoryNew())


def E(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def scalar(m, name, val, x, y):
    e = E(m, unreal.MaterialExpressionScalarParameter, x, y)
    e.set_editor_property("parameter_name", name); e.set_editor_property("default_value", val)
    return e


def vec(m, name, val, x, y):
    e = E(m, unreal.MaterialExpressionVectorParameter, x, y)
    e.set_editor_property("parameter_name", name); e.set_editor_property("default_value", unreal.LinearColor(*val))
    return e


def usage(m):
    for f in ("used_with_instanced_static_meshes", "used_with_nanite", "used_with_static_lighting"):
        try:
            m.set_editor_property(f, True)
        except Exception as ex:
            L("W3 usage %s: %s" % (f, ex))


def custom(m, code, inputs, outputs, x=-500, y=0, desc="W3"):
    cu = E(m, unreal.MaterialExpressionCustom, x, y)
    cu.set_editor_property("code", code)
    cu.set_editor_property("description", desc)
    cu.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    ins = []
    for n in inputs:
        ci = unreal.CustomInput(); ci.set_editor_property("input_name", n); ins.append(ci)
    cu.set_editor_property("inputs", ins)
    outs = []
    T = {1: unreal.CustomMaterialOutputType.CMOT_FLOAT1, 2: unreal.CustomMaterialOutputType.CMOT_FLOAT2,
         3: unreal.CustomMaterialOutputType.CMOT_FLOAT3, 4: unreal.CustomMaterialOutputType.CMOT_FLOAT4}
    for n, k in outputs:
        co = unreal.CustomOutput(); co.set_editor_property("output_name", n); co.set_editor_property("output_type", T[k]); outs.append(co)
    cu.set_editor_property("additional_outputs", outs)
    return cu


def make_mi(name, parent, scalars=None, vectors=None, textures=None, folder=HMI, **kw):
    return brlib.make_mi(name, parent, scalars, vectors, textures, folder=folder, **kw)


def mi_from_gltf(src, name):
    """Interchange glTF MI -> MI of M_BR_PBR (ARM = glTF ORM image) in /Game/Range/Hero/MI."""
    tex, sc, vv, parent = brlib.gltf_params(src)
    base = vv.get("BaseColorFactor")
    bc = [base.r, base.g, base.b, 1.0] if base else [1, 1, 1, 1]
    scal = {"UseBaseTex": 1.0 if tex.get("BaseColorTexture") else 0.0,
            "UseARM": 1.0 if tex.get("MetallicRoughnessTexture") else 0.0,
            "Roughness": sc.get("RoughnessFactor", 1.0), "Metallic": sc.get("MetallicFactor", 1.0),
            "NormalStrength": 1.0 if tex.get("NormalTexture") else 0.0, "AOStrength": 1.0}
    texs = {"BaseColorTex": tex.get("BaseColorTexture"), "ARMTex": tex.get("MetallicRoughnessTexture"), "NormalTex": tex.get("NormalTexture")}
    for k in ("MetallicRoughnessTexture",):
        t = tex.get(k)
        if t:
            t.set_editor_property("srgb", False)
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
            eal.save_loaded_asset(t)
    return make_mi(name, M_PBR, scal, {"BaseTint": bc}, texs)


def load_swaps():
    return json.load(open(SWAPS)) if os.path.exists(SWAPS) else {}


def save_swaps(s):
    json.dump(s, open(SWAPS, "w"), indent=1)


def record(swaps, label, comp_idx, kind, old, new):
    """kind: mesh | mat<i> | hidden ; first recorded 'old' value is kept (the original)."""
    key = "%s|%d|%s" % (label, comp_idx, kind)
    if key not in swaps:
        swaps[key] = {"old": old, "new": new}
    else:
        swaps[key]["new"] = new


def pathname(o):
    return o.get_path_name().split(".")[0] if o else None
