# Shared helpers for the range-content UE scripts (materials, MIs, spawning, transforms).
import os, re, unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
MAT = "/Game/Range/Materials"
MI_DIR = "/Game/Range/Content/MI"
M_PBR = MAT + "/M_BR_PBR"
M_FOL = MAT + "/M_BR_Foliage"
_loaded = {}


def load(p):
    if p not in _loaded:
        _loaded[p] = eal.load_asset(p) if eal.does_asset_exist(p) else None
    return _loaded[p]


def srgb2lin(c):
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def safe(n):
    return re.sub(r"[^A-Za-z0-9_]", "_", n)


def make_mi(name, parent_path, scalars=None, vectors=None, textures=None, blend=None, two_sided=None, folder=MI_DIR, shading=None):
    path = folder + "/" + name
    mi = load(path)
    if mi is None:
        mi = AT.create_asset(name, folder, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
        _loaded[path] = mi
    MEL.set_material_instance_parent(mi, load(parent_path))
    for k, v in (scalars or {}).items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
    for k, v in (vectors or {}).items():
        MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(*v))
    for k, v in (textures or {}).items():
        if v is not None:
            MEL.set_material_instance_texture_parameter_value(mi, k, v)
    bpo = mi.get_editor_property("base_property_overrides")
    if blend is not None:
        bpo.set_editor_property("override_blend_mode", True)
        bpo.set_editor_property("blend_mode", blend)
        if blend == unreal.BlendMode.BLEND_MASKED:
            bpo.set_editor_property("override_opacity_mask_clip_value", True)
            bpo.set_editor_property("opacity_mask_clip_value", 0.4)
    if two_sided is not None:
        bpo.set_editor_property("override_two_sided", True)
        bpo.set_editor_property("two_sided", two_sided)
    if shading is not None:
        try:
            bpo.set_editor_property("override_shading_model", True)
            bpo.set_editor_property("shading_model", shading)
        except Exception as ex:
            L("BRLIB shading override n/a: %s" % ex)
    mi.set_editor_property("base_property_overrides", bpo)
    MEL.update_material_instance(mi)
    eal.save_loaded_asset(mi)
    return mi


def gltf_params(src):
    """Interchange glTF MI -> dict of its texture / scalar / vector parameter values."""
    t = {p.parameter_info.name: p.parameter_value for p in src.get_editor_property("texture_parameter_values")}
    s = {p.parameter_info.name: p.parameter_value for p in src.get_editor_property("scalar_parameter_values")}
    v = {p.parameter_info.name: p.parameter_value for p in src.get_editor_property("vector_parameter_values")}
    par = src.get_editor_property("parent")
    return {str(k): x for k, x in t.items()}, {str(k): x for k, x in s.items()}, {str(k): x for k, x in v.items()}, (par.get_name() if par else "")


_conv = {}
TWO_SIDED_HINT = ("chainlink", "broom", "bristle", "paper", "leaf", "flag")


def mi_from_gltf(src, alb=1.0, tag=""):
    """Rebuild an Interchange glTF material instance as an MI of M_BR_PBR (cached)."""
    if src is None or not isinstance(src, unreal.MaterialInstance):
        return src
    key = (src.get_path_name(), round(alb, 3))
    if key in _conv:
        return _conv[key]
    if "chainlink_fence_wire" in src.get_name():
        mi = make_mi("MI_BR_ChainlinkWire", M_PBR, {"UseBaseTex": 1, "UseARM": 1, "UseAlpha": 1, "UVScale": 4.0, "Roughness": 1.0,
                     "Metallic": 1.0, "NormalStrength": 0.0}, {"BaseTint": [1, 1, 1, 1]},
                     {"BaseColorTex": load("/Game/Range/Content/Textures/T_BR_ChainlinkWire_D"),
                      "ARMTex": load("/Game/Range/Content/Textures/T_BR_ChainlinkWire_ARM")}, unreal.BlendMode.BLEND_MASKED, True)
        _conv[key] = mi
        return mi
    tex, sc, vec, parent = gltf_params(src)
    base = vec.get("BaseColorFactor")
    bc = [base.r, base.g, base.b, 1.0] if base else [1, 1, 1, 1]
    bc = [bc[0] * alb, bc[1] * alb, bc[2] * alb, 1.0]
    scal = {"UseBaseTex": 1.0 if tex.get("BaseColorTexture") else 0.0,
            "UseARM": 1.0 if tex.get("MetallicRoughnessTexture") else 0.0,
            "Roughness": sc.get("RoughnessFactor", 1.0), "Metallic": sc.get("MetallicFactor", 1.0),
            "NormalStrength": 1.0 if tex.get("NormalTexture") else 0.0}
    texs = {"BaseColorTex": tex.get("BaseColorTexture"), "ARMTex": tex.get("MetallicRoughnessTexture"), "NormalTex": tex.get("NormalTexture")}
    lname = src.get_name().lower()
    blend = None
    two = any(h in lname for h in TWO_SIDED_HINT)
    if "Mask" in parent:
        blend = unreal.BlendMode.BLEND_MASKED; scal["UseAlpha"] = 1.0
    elif "Blend" in parent or "Transmission" in parent:
        if "glass" in lname or "bulb" in lname or "Transmission" in parent:
            blend = unreal.BlendMode.BLEND_TRANSLUCENT; scal["UseAlpha"] = 1.0
            scal["Opacity"] = 0.35 if not tex.get("BaseColorTexture") else 1.0
            scal["Roughness"] = min(scal["Roughness"], 0.1)
        elif "decal" in lname:
            blend = unreal.BlendMode.BLEND_TRANSLUCENT; scal["UseAlpha"] = 1.0
        else:
            blend = unreal.BlendMode.BLEND_MASKED; scal["UseAlpha"] = 1.0
    folder_parts = src.get_path_name().split("/")
    owner = folder_parts[-3] if len(folder_parts) > 3 else "x"
    name = safe("MI_BR_%s_%s%s%s" % (owner, src.get_name(), ("_a%03d" % int(round(alb * 100))) if abs(alb - 1) > 1e-3 else "", tag))
    mi = make_mi(name, M_PBR, scal, {"BaseTint": bc}, texs, blend, two)
    _conv[key] = mi
    return mi


def g2u(x, y, z):
    return unreal.Vector(-z * 100.0, x * 100.0, y * 100.0)


def ue_transform(xf):
    loc = unreal.Vector(xf[0], xf[1], xf[2])
    q = unreal.Quat(xf[3], xf[4], xf[5], xf[6])
    return unreal.Transform(loc, q.rotator(), unreal.Vector(xf[7], xf[8], xf[9]))


def add_component(actor, cls):
    sds = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    handles = sds.k2_gather_subobject_data_for_instance(actor)
    p = unreal.AddNewSubobjectParams(parent_handle=handles[0], new_class=cls, blueprint_context=None)
    h, fail = sds.add_new_subobject(p)
    data = unreal.SubobjectDataBlueprintFunctionLibrary.get_data(h)
    return unreal.SubobjectDataBlueprintFunctionLibrary.get_object(data)


def list_meshes(folder):
    out = {}
    for a in eal.list_assets(folder, recursive=True, include_folder=False):
        if "/StaticMeshes/" not in a:
            continue
        n = a.split("/")[-1].split(".")[0]
        if n.endswith("-colonly") or n.endswith("_colonly"):
            continue
        out[n] = a.split(".")[0]
    return out


def norm(n):
    return re.sub(r"[^a-z0-9]", "", n.lower())


def tex_for_res(res):
    """Godot res:// texture path -> UE Texture2D (imported copy) or None."""
    if not res:
        return None
    base = os.path.splitext(res)[0]
    if base.startswith("res://assets/textures/"):
        return load("/Game/Imported/Textures/" + base[len("res://assets/textures/"):])
    if base.startswith("res://range/models/ground/"):
        t = load("/Game/Range/Content/Textures/ground/" + base[len("res://range/models/ground/"):])
        if t:
            return t
    m = re.match(r"res://range/models/(\w+)/(.+)$", base)
    if m:
        sub, rest = m.group(1), m.group(2)
        parts = rest.split("_")
        for i in range(1, len(parts)):
            glb = "_".join(parts[:i]); img = "_".join(parts[i:])
            t = load("/Game/Imported/Range/Models/%s/%s/Textures/%s" % (sub, glb, img))
            if t:
                return t
    if base.startswith("/Game/"):
        return load(base)
    idx = _tex_index()
    p = idx.get(os.path.basename(base).lower())
    return load(p) if p else None


_TIDX = {}


def _tex_index():
    """basename -> asset path for every texture imported under /Game/Imported/Range (fallback lookup)."""
    if not _TIDX:
        for a in eal.list_assets("/Game/Imported/Range", recursive=True, include_folder=False):
            if "/Textures/" in a:
                p = a.split(".")[0]
                _TIDX.setdefault(p.split("/")[-1].lower(), p)
        _TIDX["__n"] = str(len(_TIDX))
    return _TIDX
