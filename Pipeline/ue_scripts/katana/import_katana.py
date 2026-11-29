# W7 MELEE katana content build (headless UnrealEditor-Cmd python; saves ONLY under /Game/Melee/Katana).
#   KAT_ONLY=tex,mat,mesh,saya  (default all).  Idempotent.
#   Textures: T_Katana_*   Materials: M_Katana_*   Meshes: SM_Katana (2 LODs), SM_Katana_Saya (2 LODs)
import os
import unreal

L = unreal.log
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty
CMOT = unreal.CustomMaterialOutputType
DIR = "/Game/Melee/Katana"
TDIR = DIR + "/Textures"
SRC = "C:/Users/confido_employee/ue_scripts/katana/"
ONLY = os.environ.get("KAT_ONLY", "")
SAVED = []


def want(k):
    return not ONLY or k in ONLY.split(",")


def save(a):
    p = a.get_path_name().split(".")[0]
    assert p.startswith(DIR), p
    eal.save_asset(p, only_if_is_dirty=False)
    SAVED.append(p)


for d in (DIR, TDIR):
    if not eal.does_directory_exist(d):
        eal.make_directory(d)


def setp(o, k, v):
    try:
        o.set_editor_property(k, v)
    except Exception as ex:
        L("KAT warn: %s.%s: %s" % (o.get_name(), k, ex))


def task(f, dest, name):
    t = unreal.AssetImportTask()
    t.set_editor_property("filename", f)
    t.set_editor_property("destination_path", dest)
    t.set_editor_property("destination_name", name)
    t.set_editor_property("replace_existing", True)
    t.set_editor_property("automated", True)
    t.set_editor_property("save", False)
    return t


# ------------------------------------------------------------------------------------------------------ textures
TEX = {  # name: (kind, group)
    "T_Katana_Blade_Mask": "mask", "T_Katana_Ito_N": "normal", "T_Katana_Samegawa_N": "normal", "T_Katana_Tsuba_N": "normal",
    "T_Katana_Grain_N": "normal", "T_Katana_Samegawa_D": "color",
}
if want("tex"):
    AT.import_asset_tasks([task(SRC + "tex/" + n + ".png", TDIR, n) for n in TEX])
    for n, kind in TEX.items():
        t = eal.load_asset(TDIR + "/" + n)
        if not t:
            L("KAT ERROR texture %s missing" % n)
            continue
        if kind == "normal":
            setp(t, "compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
            setp(t, "srgb", False)
            setp(t, "lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD_NORMAL_MAP)
        elif kind == "mask":
            setp(t, "compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
            setp(t, "srgb", False)
            setp(t, "lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
            setp(t, "max_texture_size", 2048)
        else:
            setp(t, "compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
            setp(t, "srgb", True)
            setp(t, "lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
        setp(t, "max_texture_size", 2048)
        L("KAT tex %s %dx%d" % (n, t.blueprint_get_size_x(), t.blueprint_get_size_y()))
        save(t)


# ------------------------------------------------------------------------------------------------------ materials
def new_mat(name):
    p = DIR + "/" + name
    if eal.does_asset_exist(p):
        eal.delete_asset(p)
    return AT.create_asset(name, DIR, unreal.Material, unreal.MaterialFactoryNew())


def E(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def scalar(m, name, v, x, y):
    e = E(m, unreal.MaterialExpressionScalarParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("default_value", v)
    return e


def vec(m, name, v, x, y):
    e = E(m, unreal.MaterialExpressionVectorParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("default_value", unreal.LinearColor(*v))
    return e


def texobj(m, name, path, x, y, linear=True):
    e = E(m, unreal.MaterialExpressionTextureObjectParameter, x, y)
    e.set_editor_property("parameter_name", name)
    t = eal.load_asset(path)
    if t:
        e.set_editor_property("texture", t)
    else:
        L("KAT ERROR texture %s not found for %s" % (path, name))
    if linear:
        setp(e, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    return e


def texsample(m, path, x, y, normal=False, uv=None, name=None):
    e = E(m, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    e.set_editor_property("parameter_name", name or os.path.basename(path))
    t = eal.load_asset(path)
    if t:
        e.set_editor_property("texture", t)
    else:
        L("KAT ERROR texture %s not found" % path)
    setp(e, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL if normal else unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
    if uv is not None:
        MEL.connect_material_expressions(uv, "", e, "UVs")
    return e


def texcoord(m, u, v, x, y):
    e = E(m, unreal.MaterialExpressionTextureCoordinate, x, y)
    e.set_editor_property("u_tiling", u)
    e.set_editor_property("v_tiling", v)
    return e


def custom(m, code, inputs, out_type, extra_outs, x, y, desc="KAT"):
    c = E(m, unreal.MaterialExpressionCustom, x, y)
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
        if not MEL.connect_material_expressions(src[0], src[1], c, n):
            L("KAT ERROR connect %s -> %s.%s FAILED" % (src[0].get_name(), desc, n))
    return c


def conn(a, aout, prop):
    if not MEL.connect_material_property(a, aout, prop):
        L("KAT ERROR property %s from %s.%s FAILED" % (prop, a.get_name(), aout))


def finish(m, name):
    MEL.recompile_material(m)
    try:
        st = MEL.get_statistics(m)
        L("KAT stats %s: ps %d instr, vs %d, samplers %d, pixel tex samples %d" % (
            name, st.num_pixel_shader_instructions, st.num_vertex_shader_instructions, st.num_samplers, st.num_pixel_texture_samples))
    except Exception as ex:
        L("KAT stats %s failed: %s" % (name, ex))
    save(m)


HLSL_STEEL = r"""
float2 uv = UV;
float4 mk = Tex.Sample(TexSampler, uv);
float4 mt = Tex.Sample(TexSampler, uv * float2(3.0, 2.0) + float2(0.31, 0.17));
float s = min(uv.y, 1.0 - uv.y) * 2.0;           // 0 at the cutting edge, 1 at the mune
float hamon = mk.r; float scr = mk.g; float hada = mk.b;
float wear = saturate(Wear);
// polished folded steel (metal: base colour = reflectance). ji darker with fine hada, the hardened band (ha) lighter and hazier
float3 ji = float3(0.43, 0.44, 0.47) * (0.90 + 0.20 * hada);
float3 ha = float3(0.70, 0.71, 0.73) * (0.95 + 0.10 * hada);
float3 base = lerp(ji, ha, hamon);
base += 0.09 * saturate(1.0 - s / 0.05);          // the freshly polished cutting bevel
float scrAmt = scr * (0.45 + 0.9 * wear);
base *= 1.0 - 0.42 * scrAmt;
base *= 1.0 - 0.20 * wear;
float rough = lerp(0.115, 0.20, hamon) + 0.035 * abs(hada - 0.5) + scrAmt * 0.22 + wear * 0.10;
// blood: pools toward the tip and along the edge, breaks up with the tiled grain, wet gloss (rough 0.055, dielectric)
float pool = lerp(0.35, 1.0, saturate(uv.x * 1.25 - 0.05));
float edgeB = saturate(1.0 - s * 1.5);
float tip = smoothstep(0.80, 1.0, uv.x);
float n = lerp(mt.b, 1.0 - mt.g, 0.35);
float t = BloodAmount * (0.50 * pool + 0.30 * edgeB + 0.60 * tip + 0.05) * 1.25 - (1.0 - n) * 0.90;
float bm = smoothstep(0.0, 0.22, t) * step(0.001, BloodAmount);
float thick = saturate(t * 1.5);
float3 bc = lerp(float3(0.22, 0.006, 0.004), float3(0.045, 0.0015, 0.001), thick);
Rough = lerp(rough, 0.055, bm);
Metal = lerp(1.0, 0.0, bm);
return lerp(base, bc, bm);
"""


def build_materials():
    # ---- steel
    m = new_mat("M_Katana_Steel")
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -900, 0)
    ins = [("UV", (uv, "")), ("Tex", (texobj(m, "BladeMask", TDIR + "/T_Katana_Blade_Mask", -900, 120), "")),
           ("BloodAmount", (scalar(m, "BloodAmount", 0.0, -900, 260), "")), ("Wear", (scalar(m, "Wear", 0.0, -900, 340), ""))]
    c = custom(m, HLSL_STEEL, ins, CMOT.CMOT_FLOAT3, [("Rough", CMOT.CMOT_FLOAT1), ("Metal", CMOT.CMOT_FLOAT1)], -500, 0, "KAT_Steel")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "Rough", MP.MP_ROUGHNESS)
    conn(c, "Metal", MP.MP_METALLIC)
    finish(m, "M_Katana_Steel")

    def simple(name, color, metal, rough, normal=None, ntile=(1, 1), color_tex=None, ctile=(1, 1), spec=0.5, clearcoat=False):
        m = new_mat(name)
        conn(vec(m, "BaseColor", color, -600, -200), "", MP.MP_BASE_COLOR) if not color_tex else None
        if color_tex:
            cu = texcoord(m, ctile[0], ctile[1], -900, -300)
            ct = texsample(m, color_tex, -600, -300, False, cu, "ColorTex")
            tint = vec(m, "Tint", (1, 1, 1, 1), -600, -420)
            mul = E(m, unreal.MaterialExpressionMultiply, -300, -300)
            MEL.connect_material_expressions(ct, "RGB", mul, "A")
            MEL.connect_material_expressions(tint, "", mul, "B")
            conn(mul, "", MP.MP_BASE_COLOR)
        conn(scalar(m, "Metallic", metal, -600, 0), "", MP.MP_METALLIC)
        conn(scalar(m, "Roughness", rough, -600, 80), "", MP.MP_ROUGHNESS)
        conn(scalar(m, "Specular", spec, -600, 160), "", MP.MP_SPECULAR)
        if normal:
            nu = texcoord(m, ntile[0], ntile[1], -900, 300)
            ns = texsample(m, normal, -600, 300, True, nu, "NormalTex")
            conn(ns, "RGB", MP.MP_NORMAL)
        if clearcoat and False:
            m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_CLEAR_COAT)
            names = [n for n in dir(MP) if n.startswith("MP_")]
            L("KAT MaterialProperty enums: %s" % names)
            p0 = getattr(MP, "MP_CUSTOM_DATA_0", None)
            p1 = getattr(MP, "MP_CUSTOM_DATA_1", None)
            if p0 is not None and p1 is not None:
                conn(scalar(m, "ClearCoat", 1.0, -600, 240), "", p0)
                conn(scalar(m, "ClearCoatRoughness", 0.035, -600, 300), "", p1)
        finish(m, name)

    simple("M_Katana_Habaki", (0.80, 0.56, 0.21, 1), 1.0, 0.27, TDIR + "/T_Katana_Grain_N", (3, 3))
    simple("M_Katana_Tsuba", (0.050, 0.046, 0.042, 1), 0.85, 0.48, TDIR + "/T_Katana_Tsuba_N", (1, 1))
    simple("M_Katana_Ito", (0.024, 0.030, 0.075, 1), 0.0, 0.62, TDIR + "/T_Katana_Ito_N", (1, 1), spec=0.35)
    simple("M_Katana_Samegawa", (1, 1, 1, 1), 0.0, 0.42, TDIR + "/T_Katana_Samegawa_N", (1, 1), TDIR + "/T_Katana_Samegawa_D", (1, 1), spec=0.5)
    simple("M_Katana_Fuchi", (0.034, 0.030, 0.028, 1), 0.7, 0.38, TDIR + "/T_Katana_Grain_N", (3, 3))
    simple("M_Katana_Menuki", (0.84, 0.59, 0.23, 1), 1.0, 0.30, TDIR + "/T_Katana_Grain_N", (3, 3))
    simple("M_Katana_Saya", (0.006, 0.006, 0.007, 1), 0.0, 0.16, None, spec=0.65)   # black urushi: glossy dielectric (python cannot reach the clear-coat pins)


if want("mat"):
    build_materials()


# ------------------------------------------------------------------------------------------------------ meshes
KAT_SLOTS = ["M_Katana_Steel", "M_Katana_Habaki", "M_Katana_Tsuba", "M_Katana_Ito", "M_Katana_Samegawa", "M_Katana_Fuchi", "M_Katana_Menuki"]
SAYA_SLOTS = ["M_Katana_Saya", "M_Katana_Fuchi"]
SME = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem) or unreal.EditorStaticMeshLibrary
L("KAT subsystem: %s" % SME)


def import_fbx(f, name):
    ui = unreal.FbxImportUI()
    ui.set_editor_property("import_mesh", True)
    ui.set_editor_property("import_textures", False)
    ui.set_editor_property("import_materials", False)
    ui.set_editor_property("import_as_skeletal", False)
    ui.set_editor_property("import_animations", False)
    setp(ui, "automated_import_should_detect_type", False)
    setp(ui, "mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    d = ui.static_mesh_import_data
    setp(d, "combine_meshes", True)
    setp(d, "import_mesh_lods", False)
    setp(d, "static_mesh_lod_group", "KatanaProp")   # custom group defined in the tmp project Config (2 LODs, LOD1 = 20 % of the triangles)
    setp(d, "generate_lightmap_u_vs", True)
    setp(d, "auto_generate_collision", False)
    setp(d, "build_nanite", False)
    setp(d, "normal_import_method", unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
    t = task(f, DIR, name)
    t.set_editor_property("options", ui)
    AT.import_asset_tasks([t])
    return eal.load_asset(DIR + "/" + name)


def tri_count(sm, lod):
    out = []
    for lib in (SME, unreal.EditorStaticMeshLibrary):
        for fn in ("get_number_triangles", "get_number_verts"):
            f = getattr(lib, fn, None)
            if f:
                try:
                    out.append("%s=%s" % (fn, f(sm, lod)))
                except Exception as ex:
                    out.append("%s!%s" % (fn, str(ex)[:40]))
    return out or ["n/a:%s" % [n for n in dir(unreal.EditorStaticMeshLibrary) if "number" in n or "tri" in n]]


def build_mesh(name, slots):
    if eal.does_asset_exist(DIR + "/" + name):
        eal.delete_asset(DIR + "/" + name)      # a fresh import (a re-import would keep the old LOD setup)
    sm = import_fbx(SRC + "fbx/%s.fbx" % name, name)
    if not sm or not isinstance(sm, unreal.StaticMesh):
        L("KAT ERROR mesh %s missing" % name)
        return
    for i, mn in enumerate(slots):
        mat = eal.load_asset(DIR + "/" + mn)
        if mat:
            sm.set_material(i, mat)
        else:
            L("KAT ERROR material %s missing" % mn)
    try:
        ns = sm.get_editor_property("nanite_settings")
        ns.set_editor_property("enabled", False)
        sm.set_editor_property("nanite_settings", ns)
    except Exception as ex:
        L("KAT nanite %s: %s" % (name, ex))
    try:
        SME.remove_collisions(sm)
    except Exception as ex:
        L("KAT collisions: %s" % ex)
    b = sm.get_bounding_box()
    nl = sm.get_num_lods()
    try:
        L("KAT mesh %s registry tags: %s" % (name, {k: eal.get_metadata_tag(sm, k) for k in ("Triangles", "Vertices", "LODs", "ApproxSize", "NaniteTriangles")}))
    except Exception as ex:
        L("KAT tags: %s" % ex)
    L("KAT mesh %s bounds min %s max %s" % (name, b.min, b.max))
    L("KAT mesh %s LODs %d tris per LOD %s verts %s" % (name, nl, [sm.get_num_triangles(i) for i in range(nl)], [sm.get_num_vertices(i) for i in range(nl)]))
    L("KAT StaticMesh methods: %s" % [n for n in dir(sm) if ("num" in n or "tri" in n or "section" in n or "vert" in n) and not n.startswith("_")])
    try:
        ar = unreal.AssetRegistryHelpers.get_asset_registry()
        ad = ar.get_asset_by_object_path(DIR + "/" + name + "." + name)
        L("KAT registry tags %s: %s" % (name, {k: str(ad.get_tag_value(k)) for k in ("Triangles", "Vertices", "LODs", "NaniteTriangles")}))
    except Exception as ex:
        L("KAT registry: %s" % ex)
    L("KAT mesh %s slots %s" % (name, [(str(s.material_slot_name), s.material_interface.get_name() if s.material_interface else None) for s in sm.static_materials]))
    save(sm)


if want("mesh"):
    build_mesh("SM_Katana", KAT_SLOTS)
if want("saya"):
    build_mesh("SM_Katana_Saya", SAYA_SLOTS)
L("KAT saved: %s" % SAVED)
