# W14 TOWN step 2 (ue-py-gpu): ground textures + landscape / dig-patch materials for Vellmont.
#   /Game/BRMaps/Town/Terrain/Textures/Slices/T_TownAlb_<i>, T_TownNrao_<i>  -> TA_TownAlbH (sRGB), TA_TownNRAO (linear)
#   /Game/BRMaps/Town/Terrain/Textures/T_TownSplatA / T_TownSplatB  (world-mapped layer weights, uncompressed)
#   /Game/BRMaps/Town/Terrain/M_BRTerrain_Landscape_TownBase  (masked; dig hole mask baked for the Town landscape frame)
#   /Game/BRMaps/Town/Terrain/M_BRTerrain_Landscape_Town      (MaterialInstance assigned to the landscape; the name holds
#                                                              terrain.json landscapeMaterialKey "M_BRTerrain_Landscape")
#   /Game/BRMaps/Town/Terrain/M_BRTerrain_Patch_Town          (opaque, same look + fresh soil by vertex colour R)
import json, os, sys, unreal
HERE = 'C:/Users/confido_employee/ue_scripts/maps/town'
sys.path.insert(0, HERE)
import town_layout as T

DATA = HERE + '/data'
ROOT = '/Game/BRMaps/Town/Terrain'
TEX = ROOT + '/Textures'
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty
L = unreal.log
COT = unreal.CustomMaterialOutputType


def import_tex(src, dest, name):
    t = unreal.AssetImportTask()
    t.filename = src; t.destination_path = dest; t.destination_name = name
    t.automated = True; t.save = False; t.replace_existing = True
    AT.import_asset_tasks([t])
    return unreal.load_asset(dest + '/' + name)


def save(a):
    for i in range(10):
        if eal.save_loaded_asset(a, False):
            return True
        import time; time.sleep(5)
    L('TOWNA save FAILED %s' % a.get_path_name())
    return False


# ------------------------------------------------------------------------------------------- textures
SKIP_TEX = os.path.exists(DATA + '/skip_tex.flag') and eal.does_asset_exist(TEX + '/TA_TownAlbH')
if not SKIP_TEX:
    sl = {'alb': [], 'nrao': []}
    for tag in ('alb', 'nrao'):
        for i in range(len(T.LAYERS)):
            tx = import_tex('%s/slices/%s_%d.png' % (DATA, tag, i), TEX + '/Slices', 'T_Town%s_%d' % (tag.capitalize(), i))
            tx.set_editor_property('srgb', tag == 'alb')
            tx.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_DEFAULT)
            sl[tag].append(tx)
    lib = unreal.RangeTerrainEditorLibrary
    ta_alb = lib.create_texture_array(sl['alb'], TEX + '/TA_TownAlbH', True, False)
    ta_nrao = lib.create_texture_array(sl['nrao'], TEX + '/TA_TownNRAO', False, True)
    for s in sl['alb'] + sl['nrao'] + [ta_alb, ta_nrao]:
        save(s)
else:
    ta_alb = unreal.load_asset(TEX + '/TA_TownAlbH'); ta_nrao = unreal.load_asset(TEX + '/TA_TownNRAO')
splats = []
for n in ('a', 'b'):
    tx = import_tex(DATA + '/splat_%s.png' % n, TEX, 'T_TownSplat' + n.upper())
    tx.set_editor_property('srgb', False)
    tx.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
    tx.set_editor_property('address_x', unreal.TextureAddress.TA_CLAMP)
    tx.set_editor_property('address_y', unreal.TextureAddress.TA_CLAMP)
    tx.set_editor_property('lod_group', unreal.TextureGroup.TEXTUREGROUP_WORLD)
    tx.set_editor_property('never_stream', True)
    save(tx)
    splats.append(tx)
L('TOWNA textures %s %s %s' % (ta_alb, ta_nrao, splats))
rt_near = unreal.load_asset('/Game/BRTerrain/RT_BRTerrain_MaskNear')
assert rt_near, 'RT_BRTerrain_MaskNear missing'

# ------------------------------------------------------------------------------------------- materials
ox, oy = T.LS_ORIGIN
consts = ['static const float2 LS_O = float2(%.1f, %.1f);' % (ox * 100, oy * 100),
          'static const float LS_EXT = %.1f;' % (T.LS_EXTENT * 100)]
for i, lay in enumerate(T.LAYERS):
    consts.append('static const float TILE%d = %.1f;' % (i, T.TILE_M[lay] * 100))
GROUND = open(HERE + '/town_ground.hlsl').read().replace('@CONSTS@', '\n'.join(consts))
NQ = T.LS_SIZE - 1
MASK = """// TERRAIN dig hole mask for the Town landscape (1 texel per 0.5 m quad, RT_BRTerrain_MaskNear, origin = landscape quad 0)
const float3 NearP = float3(%.1f, %.1f, %.1f);
const float4 NearS = float4(%d.0, %d.0, 1.0 / %d.0, 1.0 / %d.0);
float2 q = (WPos.xy - NearP.xy) / NearP.z;
if (q.x >= 0.0 && q.y >= 0.0 && q.x < NearS.x && q.y < NearS.y)
{
    return 1.0 - Near.SampleLevel(NearSampler, (floor(q) + 0.5) * NearS.zw, 0).r;
}
return 1.0;
""" % (ox * 100, oy * 100, T.LS_QUAD * 100, NQ, NQ, NQ, NQ)
WET = """// wet ground under the night preset: its atmosphere light is the blue moon (b/r ~1.7) vs the warm day sun (b/r ~0.8).
// A colour ratio, so it does not depend on how the illuminance node is scaled / pre-exposed (an absolute lux threshold
// left the day avenue half wet). + WetBias (MI) for a rain-soaked look in any preset.
float br = Illum.b / max(Illum.r, 1e-6);
float lit = step(1e-8, Illum.r + Illum.b);
return saturate(WetBias + AutoWet * lit * smoothstep(1.1, 1.35, br));
"""
FRESH = """// fresh-dug soil over the ground look (dig patches, clumps): vertex colour R = disturbed
float f = saturate(VC.r);
if (f <= 0.002) return C;
float2 p = WPos.xy / 170.0;
float3 d1 = Alb.Sample(AlbSampler, float3(p, 2.0)).rgb;
float3 d2 = Alb.Sample(AlbSampler, float3(p * 3.1 + 0.37, 2.0)).rgb;
float3 fresh = lerp(d1, d2, 0.45) * float3(0.58, 0.52, 0.45);
return lerp(C, fresh, f);
"""


def custom(m, code, desc, inputs, out_type, x, y, outs=()):
    cu = MEL.create_material_expression(m, unreal.MaterialExpressionCustom, x, y)
    cu.set_editor_property('code', code)
    cu.set_editor_property('description', desc)
    cu.set_editor_property('output_type', out_type)
    cis = []
    for n, _, _ in inputs:
        ci = unreal.CustomInput(); ci.set_editor_property('input_name', n); cis.append(ci)
    cu.set_editor_property('inputs', cis)
    if outs:
        os_ = []
        for n, t in outs:
            co = unreal.CustomOutput(); co.set_editor_property('output_name', n); co.set_editor_property('output_type', t); os_.append(co)
        cu.set_editor_property('additional_outputs', os_)
    for n, e, pin in inputs:
        MEL.connect_material_expressions(e, pin, cu, n)
    return cu


def scalar(m, name, val, x, y):
    s = MEL.create_material_expression(m, unreal.MaterialExpressionScalarParameter, x, y)
    s.set_editor_property('parameter_name', name); s.set_editor_property('default_value', val)
    return s


def texobj(m, name, tex, st, x, y):
    to = MEL.create_material_expression(m, unreal.MaterialExpressionTextureObjectParameter, x, y)
    to.set_editor_property('parameter_name', name)
    to.set_editor_property('texture', tex)
    to.set_editor_property('sampler_type', st)
    return to


def build(path, masked, fresh):
    pkg, name = path.rsplit('/', 1)
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    m = AT.create_asset(name, pkg, unreal.Material, unreal.MaterialFactoryNew())
    m.set_editor_property('tangent_space_normal', False)
    m.set_editor_property('used_with_nanite', True)
    m.set_editor_property('used_with_instanced_static_meshes', True)
    if masked:
        m.set_editor_property('blend_mode', unreal.BlendMode.BLEND_MASKED)
        m.set_editor_property('opacity_mask_clip_value', 0.5)
    X = -1600; y = -600
    wp = MEL.create_material_expression(m, unreal.MaterialExpressionWorldPosition, X, y); y += 80
    cp = MEL.create_material_expression(m, unreal.MaterialExpressionCameraPositionWS, X, y); y += 80
    vn = MEL.create_material_expression(m, unreal.MaterialExpressionVertexNormalWS, X, y); y += 80
    alb = texobj(m, 'Tex_Alb', ta_alb, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, X, y); y += 140
    nra = texobj(m, 'Tex_Nrao', ta_nrao, unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR, X, y); y += 140
    sa = texobj(m, 'Tex_SplatA', splats[0], unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR, X, y); y += 140
    sb = texobj(m, 'Tex_SplatB', splats[1], unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR, X, y); y += 140
    grime = scalar(m, 'Grime', 0.6, X, y); y += 80
    # wetness from the atmosphere light (night preset) + bias
    try:
        il = MEL.create_material_expression(m, unreal.MaterialExpressionSkyAtmosphereLightIlluminance, X - 300, y)
        il.set_editor_property('light_index', 0)
        MEL.connect_material_expressions(wp, '', il, 'WorldPosition')
    except Exception as ex:
        L('TOWNA no SkyAtmosphereLightIlluminance (%s): constant day' % ex)
        il = MEL.create_material_expression(m, unreal.MaterialExpressionConstant3Vector, X - 300, y)
        il.set_editor_property('constant', unreal.LinearColor(1e5, 1e5, 1e5, 1))
    wb = scalar(m, 'WetBias', 0.0, X - 300, y + 80)
    aw = scalar(m, 'AutoWet', 1.0, X - 300, y + 160)
    wet = custom(m, WET, 'Town wetness', [('Illum', il, ''), ('WetBias', wb, ''), ('AutoWet', aw, '')], COT.CMOT_FLOAT1, X, y + 80)
    ins = [('WPos', wp, ''), ('CamPos', cp, ''), ('VNrm', vn, ''), ('Alb', alb, ''), ('Nrao', nra, ''), ('SA', sa, ''), ('SB', sb, ''),
           ('Wet', wet, ''), ('Grime', grime, '')]
    gr = custom(m, GROUND, 'Vellmont ground (8 layers)', ins, COT.CMOT_FLOAT3, -700, 0,
                outs=[('Rough', COT.CMOT_FLOAT1), ('AOut', COT.CMOT_FLOAT1), ('NrmWS', COT.CMOT_FLOAT3), ('Spec', COT.CMOT_FLOAT1)])
    base, base_pin = gr, ''
    if fresh:
        vc = MEL.create_material_expression(m, unreal.MaterialExpressionVertexColor, -700, -500)
        fr = custom(m, FRESH, 'fresh soil', [('C', gr, ''), ('VC', vc, ''), ('WPos', wp, ''), ('Alb', alb, '')], COT.CMOT_FLOAT3, -300, -400)
        base = fr
    MEL.connect_material_property(base, base_pin, MP.MP_BASE_COLOR)
    MEL.connect_material_property(gr, 'Rough', MP.MP_ROUGHNESS)
    MEL.connect_material_property(gr, 'Spec', MP.MP_SPECULAR)
    MEL.connect_material_property(gr, 'AOut', MP.MP_AMBIENT_OCCLUSION)
    MEL.connect_material_property(gr, 'NrmWS', MP.MP_NORMAL)
    if masked:
        rt = texobj(m, 'Tex_DigMaskNear', rt_near, unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR, X, 900)
        mk = custom(m, MASK, 'BRTerrain dig mask (Town)', [('WPos', wp, ''), ('Near', rt, '')], COT.CMOT_FLOAT1, -700, 900)
        MEL.connect_material_property(mk, '', MP.MP_OPACITY_MASK)
    MEL.recompile_material(m)
    MEL.layout_material_expressions(m)
    save(m)
    st = MEL.get_statistics(m)
    L('TOWNA material %s ps=%s samplers=%s' % (path, st.num_pixel_shader_instructions, st.num_samplers))
    return m


base = build(ROOT + '/M_BRTerrain_Landscape_TownBase', True, False)
patch = build(ROOT + '/M_BRTerrain_Patch_Town', False, True)
mi_path = ROOT + '/M_BRTerrain_Landscape_Town'
if eal.does_asset_exist(mi_path):
    mi = unreal.load_asset(mi_path)
else:
    mi = AT.create_asset('M_BRTerrain_Landscape_Town', ROOT, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
MEL.set_material_instance_parent(mi, base)
save(mi)
unreal.RangeTerrainEditorLibrary.finish_all_compilation()
L('TOWNA_DONE')
