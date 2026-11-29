# Master materials for the range content (run with ue-py-gpu so shaders compile):
#   M_BR_PBR      opaque/masked/translucent-by-MI-override PBR: BaseColorTex*BaseTint, ARM (R AO, G rough, B metal), Normal (DX)
#   M_BR_Foliage  masked two-sided foliage (leaf cards): BaseColorTex alpha mask, normal, subsurface
#   M_BR_Grass    vertex-colour grass clumps (R = height fraction -> base..tip colour), two-sided
#   M_BR_Decal    deferred decal: texture * Tint, opacity = tex.a * Strength
import unreal
L = unreal.log
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
DIR = "/Game/Range/Materials"
MP = unreal.MaterialProperty
DEF_ALB = eal.load_asset("/Game/Imported/Range/Models/structures/shed/Textures/shed_posts_albedo")
DEF_ARM = eal.load_asset("/Game/Imported/Range/Models/structures/shed/Textures/shed_posts_orm")
DEF_NRM = unreal.load_object(None, "/Engine/EngineMaterials/DefaultNormal.DefaultNormal")
L("BRMAT default normal %s" % DEF_NRM)


def new_mat(name):
    path = DIR + "/" + name
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    return AT.create_asset(name, DIR, unreal.Material, unreal.MaterialFactoryNew())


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


def tex(m, name, t, stype, x, y, uv=None):
    e = E(m, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("texture", t)
    e.set_editor_property("sampler_type", stype)
    if uv is not None:
        MEL.connect_material_expressions(uv, "", e, "UVs")
    return e


def op(m, cls, a, a_out, b, b_out, x, y):
    e = E(m, cls, x, y)
    MEL.connect_material_expressions(a, a_out, e, "A")
    MEL.connect_material_expressions(b, b_out, e, "B")
    return e


def lerp(m, a, a_out, b, b_out, alpha, al_out, x, y):
    e = E(m, unreal.MaterialExpressionLinearInterpolate, x, y)
    MEL.connect_material_expressions(a, a_out, e, "A")
    MEL.connect_material_expressions(b, b_out, e, "B")
    MEL.connect_material_expressions(alpha, al_out, e, "Alpha")
    return e


def const(m, v, x, y):
    e = E(m, unreal.MaterialExpressionConstant, x, y); e.set_editor_property("r", v); return e


def uv_node(m):
    tc = E(m, unreal.MaterialExpressionTextureCoordinate, -1500, 0)
    s = scalar(m, "UVScale", 1.0, -1500, 100)
    return op(m, unreal.MaterialExpressionMultiply, tc, "", s, "", -1350, 50)


def usage(m):
    for f in ("used_with_instanced_static_meshes", "used_with_nanite", "used_with_static_lighting"):
        try:
            m.set_editor_property(f, True)
        except Exception as ex:
            L("BRMAT usage %s: %s" % (f, ex))


def build_pbr():
    m = new_mat("M_BR_PBR")
    usage(m)
    uv = uv_node(m)
    bt = tex(m, "BaseColorTex", DEF_ALB, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -1100, -400, uv)
    use_b = scalar(m, "UseBaseTex", 0.0, -1100, -200)
    one = const(m, 1.0, -900, -500)
    bsel = lerp(m, one, "", bt, "RGB", use_b, "", -800, -400)
    tint = vec(m, "BaseTint", (1, 1, 1, 1), -800, -250)
    base = op(m, unreal.MaterialExpressionMultiply, bsel, "", tint, "", -600, -350)
    MEL.connect_material_property(base, "", MP.MP_BASE_COLOR)
    at = tex(m, "ARMTex", DEF_ARM, unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR, -1100, 0, uv)
    use_a = scalar(m, "UseARM", 0.0, -1100, 200)
    r_t = lerp(m, one, "", at, "G", use_a, "", -800, 0)
    rough = op(m, unreal.MaterialExpressionMultiply, r_t, "", scalar(m, "Roughness", 0.6, -800, 120), "", -600, 0)
    MEL.connect_material_property(rough, "", MP.MP_ROUGHNESS)
    m_t = lerp(m, one, "", at, "B", use_a, "", -800, 220)
    metal = op(m, unreal.MaterialExpressionMultiply, m_t, "", scalar(m, "Metallic", 0.0, -800, 340), "", -600, 220)
    MEL.connect_material_property(metal, "", MP.MP_METALLIC)
    ao_a = op(m, unreal.MaterialExpressionMultiply, use_a, "", scalar(m, "AOStrength", 1.0, -1000, 450), "", -850, 450)
    ao = lerp(m, one, "", at, "R", ao_a, "", -600, 420)
    MEL.connect_material_property(ao, "", MP.MP_AMBIENT_OCCLUSION)
    nt = tex(m, "NormalTex", DEF_NRM, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL, -1100, 600, uv)
    flat = E(m, unreal.MaterialExpressionConstant3Vector, -900, 750)
    flat.set_editor_property("constant", unreal.LinearColor(0, 0, 1, 0))
    nrm = lerp(m, flat, "", nt, "RGB", scalar(m, "NormalStrength", 1.0, -900, 850), "", -600, 650)
    MEL.connect_material_property(nrm, "", MP.MP_NORMAL)
    # opacity (used only when an MI overrides the blend mode to masked / translucent)
    use_al = scalar(m, "UseAlpha", 0.0, -1100, 950)
    alpha = lerp(m, one, "", bt, "A", use_al, "", -800, 950)
    opac = op(m, unreal.MaterialExpressionMultiply, alpha, "", scalar(m, "Opacity", 1.0, -800, 1080), "", -600, 1000)
    MEL.connect_material_property(opac, "", MP.MP_OPACITY)
    MEL.connect_material_property(alpha, "", MP.MP_OPACITY_MASK)
    MEL.recompile_material(m)
    eal.save_loaded_asset(m)
    return m


def build_foliage():
    m = new_mat("M_BR_Foliage")
    usage(m)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
    m.set_editor_property("dithered_lod_transition", True)
    m.set_editor_property("opacity_mask_clip_value", 0.4)
    uv = uv_node(m)
    bt = tex(m, "BaseColorTex", DEF_ALB, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -1100, -300, uv)
    tint = vec(m, "BaseTint", (1, 1, 1, 1), -900, -150)
    base = op(m, unreal.MaterialExpressionMultiply, bt, "RGB", tint, "", -600, -300)
    MEL.connect_material_property(base, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(bt, "A", MP.MP_OPACITY_MASK)
    sss = op(m, unreal.MaterialExpressionMultiply, base, "", vec(m, "SubsurfaceTint", (0.55, 0.6, 0.3, 1), -800, -50), "", -500, -100)
    MEL.connect_material_property(sss, "", MP.MP_SUBSURFACE_COLOR)
    MEL.connect_material_property(scalar(m, "Roughness", 0.65, -600, 50), "", MP.MP_ROUGHNESS)
    MEL.connect_material_property(scalar(m, "Specular", 0.35, -600, 150), "", MP.MP_SPECULAR)
    nt = tex(m, "NormalTex", DEF_NRM, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL, -1100, 300, uv)
    MEL.connect_material_property(nt, "RGB", MP.MP_NORMAL)
    MEL.recompile_material(m)
    eal.save_loaded_asset(m)


def build_grass():
    m = new_mat("M_BR_Grass")
    usage(m)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
    vc = E(m, unreal.MaterialExpressionVertexColor, -1000, 0)
    col = lerp(m, vec(m, "BaseColor", (0.06, 0.075, 0.03, 1), -900, -250), "", vec(m, "TipColor", (0.17, 0.2, 0.075, 1), -900, -120), "", vc, "R", -600, -150)
    MEL.connect_material_property(col, "", MP.MP_BASE_COLOR)
    sss = op(m, unreal.MaterialExpressionMultiply, col, "", const(m, 0.8, -700, 50), "", -450, 50)
    MEL.connect_material_property(sss, "", MP.MP_SUBSURFACE_COLOR)
    MEL.connect_material_property(scalar(m, "Roughness", 0.75, -600, 150), "", MP.MP_ROUGHNESS)
    MEL.connect_material_property(scalar(m, "Specular", 0.3, -600, 250), "", MP.MP_SPECULAR)
    MEL.recompile_material(m)
    eal.save_loaded_asset(m)


def build_decal():
    m = new_mat("M_BR_Decal")
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    bt = tex(m, "DecalTex", DEF_ALB, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -900, 0)
    base = op(m, unreal.MaterialExpressionMultiply, bt, "RGB", vec(m, "Tint", (1, 1, 1, 1), -900, 200), "", -500, 0)
    MEL.connect_material_property(base, "", MP.MP_BASE_COLOR)
    op_ = op(m, unreal.MaterialExpressionMultiply, bt, "A", scalar(m, "Strength", 0.8, -900, 300), "", -500, 200)
    MEL.connect_material_property(op_, "", MP.MP_OPACITY)
    MEL.connect_material_property(scalar(m, "Roughness", 0.95, -600, 400), "", MP.MP_ROUGHNESS)
    MEL.recompile_material(m)
    eal.save_loaded_asset(m)


build_pbr()
build_foliage()
build_grass()
build_decal()
for n in ("M_BR_PBR", "M_BR_Foliage", "M_BR_Grass", "M_BR_Decal"):
    m = eal.load_asset(DIR + "/" + n)
    try:
        st = MEL.get_statistics(m)
        L("BRMAT %s ok vs=%s ps=%s" % (n, st.num_vertex_shader_instructions, st.num_pixel_shader_instructions))
    except Exception as ex:
        L("BRMAT %s stats err %s" % (n, ex))
L("BRMAT DONE")
