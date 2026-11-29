# W9 MHGORE: shared helpers for the BR MetaHuman face materials (headless editor python).
import json
import os
import unreal

L = unreal.log
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty
CMOT = unreal.CustomMaterialOutputType
FI = unreal.FunctionInputType
DIR = "/Game/BRHumanMH/Materials"
PROJ = "C:/Users/confido_employee/BallisticRangeUE"
SAVED = []
STATS = []


def log(s):
    L("MHG " + s)


def args():
    d = {}
    for kv in os.environ.get("MHG_ARGS", "").split():
        if "=" in kv:
            k, v = kv.split("=", 1)
            d[k] = v
    return d


def save(a):
    p = a.get_path_name().split(".")[0]
    assert p.startswith(DIR), p
    eal.save_asset(p, only_if_is_dirty=False)
    SAVED.append(p)


def ensure_dir(d):
    if not eal.does_directory_exist(d):
        eal.make_directory(d)


def setp(o, k, v):
    try:
        o.set_editor_property(k, v)
        return True
    except Exception as ex:
        log("setp %s.%s: %s" % (o.get_name(), k, ex))
        return False


def E(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def EF(f, cls, x, y):
    return MEL.create_material_expression_in_function(f, cls, x, y)


def X(owner, cls, x, y):
    return EF(owner, cls, x, y) if isinstance(owner, unreal.MaterialFunction) else E(owner, cls, x, y)


def scalar(o, name, v, x, y, group="BR"):
    e = X(o, unreal.MaterialExpressionScalarParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("default_value", v)
    setp(e, "group", group)
    return e


def const(o, v, x, y):
    e = X(o, unreal.MaterialExpressionConstant, x, y)
    e.set_editor_property("r", v)
    return e


def texobj_param(o, name, path, x, y, linear=False, group="BR"):
    e = X(o, unreal.MaterialExpressionTextureObjectParameter, x, y)
    e.set_editor_property("parameter_name", name)
    setp(e, "group", group)
    t = eal.load_asset(path) if path else None
    if t:
        e.set_editor_property("texture", t)
    if linear:
        setp(e, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    return e


def texsample(o, tex_expr, uv_expr, x, y, clamp=False, sampler_type=None):
    s = X(o, unreal.MaterialExpressionTextureSample, x, y)
    if not MEL.connect_material_expressions(tex_expr, "", s, "Tex"):
        log("texsample Tex connect failed")
    if uv_expr is not None and not MEL.connect_material_expressions(uv_expr, "", s, "UVs"):
        log("texsample UVs connect failed")
    setp(s, "sampler_source", unreal.SamplerSourceMode.SSM_CLAMP_WORLD_GROUP_SETTINGS if clamp else unreal.SamplerSourceMode.SSM_WRAP_WORLD_GROUP_SETTINGS)
    if sampler_type is not None:
        setp(s, "sampler_type", sampler_type)
    return s


def texture_const_sample(o, path, uv_expr, x, y, sampler_type=None):
    s = X(o, unreal.MaterialExpressionTextureSample, x, y)
    t = eal.load_asset(path)
    if t:
        s.set_editor_property("texture", t)
    else:
        log("texture missing " + path)
    if uv_expr is not None:
        MEL.connect_material_expressions(uv_expr, "", s, "UVs")
    setp(s, "sampler_source", unreal.SamplerSourceMode.SSM_WRAP_WORLD_GROUP_SETTINGS)
    if sampler_type is not None:
        setp(s, "sampler_type", sampler_type)
    return s


def mpc_param(o, name, x, y):
    e = X(o, unreal.MaterialExpressionCollectionParameter, x, y)
    c = eal.load_asset("/Game/BRHuman/Blood/MPC_BRB")
    if c:
        e.set_editor_property("collection", c)
    e.set_editor_property("parameter_name", name)
    return e


def custom(o, code, inputs, out_type, extra_outs, x, y, desc):
    c = X(o, unreal.MaterialExpressionCustom, x, y)
    c.set_editor_property("code", code)
    c.set_editor_property("description", desc)
    c.set_editor_property("output_type", out_type)
    ins = []
    for n, _ in inputs:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", n)
        ins.append(ci)
    c.set_editor_property("inputs", ins)
    outs = []
    for n, t in extra_outs:
        co = unreal.CustomOutput()
        co.set_editor_property("output_name", n)
        co.set_editor_property("output_type", t)
        outs.append(co)
    c.set_editor_property("additional_outputs", outs)
    for n, src in inputs:
        if src is None:
            continue
        if not MEL.connect_material_expressions(src[0], src[1], c, n):
            log("connect %s.%s -> %s.%s FAILED" % (src[0].get_name(), src[1], desc, n))
    return c


def fn_input(f, name, t, prio, x, y, preview=None):
    e = EF(f, unreal.MaterialExpressionFunctionInput, x, y)
    e.set_editor_property("input_name", name)
    e.set_editor_property("input_type", t)
    e.set_editor_property("sort_priority", prio)
    if preview is not None:
        e.set_editor_property("use_preview_value_as_default", True)
        pv = e.get_editor_property("preview_value")
        for k in ("x", "y", "z", "w"):
            try:
                setattr(pv, k, float(preview))
            except Exception:
                pass
        e.set_editor_property("preview_value", pv)
    return e


def fn_output(f, name, prio, x, y):
    o = EF(f, unreal.MaterialExpressionFunctionOutput, x, y)
    o.set_editor_property("output_name", name)
    o.set_editor_property("sort_priority", prio)
    return o


# Every MaterialAttributes pin (Break outputs == Make inputs): pass-through of what we do not modify
ATTR_PINS = ["BaseColor", "Metallic", "Specular", "Roughness", "Anisotropy", "EmissiveColor", "Opacity", "OpacityMask", "Normal", "Tangent",
             "WorldPositionOffset", "SubsurfaceColor", "ClearCoat", "ClearCoatRoughness", "AmbientOcclusion", "Refraction",
             "CustomizedUV0", "CustomizedUV1", "CustomizedUV2", "CustomizedUV3", "CustomizedUV4", "CustomizedUV5", "CustomizedUV6", "CustomizedUV7",
             "PixelDepthOffset", "ShadingModel", "Displacement", "SurfaceThickness"]


def passthrough(o, brk, mk, skip):
    ok, bad = [], []
    for p in ATTR_PINS:
        if p in skip:
            continue
        if MEL.connect_material_expressions(brk, p, mk, p):
            ok.append(p)
        else:
            bad.append(p)
    return ok, bad


def stats(m, name):
    try:
        st = MEL.get_statistics(m)
        s = "%s: ps %d instr, vs %d, samplers %d, pixel tex samples %d" % (name, st.num_pixel_shader_instructions, st.num_vertex_shader_instructions,
                                                                          st.num_samplers, st.num_pixel_texture_samples)
        STATS.append(s)
        log("stats " + s)
    except Exception as ex:
        log("stats %s failed: %s" % (name, ex))


def load(path):
    if "." not in path.split("/")[-1]:
        path = path + "." + path.split("/")[-1]
    return unreal.load_object(None, path)


def chain(mi):
    out = []
    x = mi
    while x is not None:
        out.append(x)
        x = x.get_editor_property("parent") if isinstance(x, unreal.MaterialInstance) else None
    return out


def base_of(mi):
    c = chain(mi)
    return c[-1] if c and isinstance(c[-1], unreal.Material) else None


def scan_plugin():
    try:
        unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous(["/MetaHumanCharacter"], True)
    except Exception as ex:
        log("scan failed %s" % ex)
