# W14 TOWN step 3 (ue-py): Town-owned surface materials for the pieces TOWN builds itself (kerbs, town-hall podium and
# steps, station clock attic, clock faces, council chamber room, dressing not in the KIT catalog).
#   /Game/BRMaps/Town/Materials/M_Town_Tri   triplanar (world-aligned, no UV stretch on scaled boxes) from the ground
#                                            texture slices; Tint / Scale (1/m) / RoughMul / Emissive params
#   MI_Town_<Class>_<Name>                   names carry classify.json keywords (stone / concrete / masonry / steel /
#                                            glass / wood / fabric / paper) so bullets and fragments classify correctly
import json, sys, unreal
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/town')
import townlib as K

MDIR = K.ASSETS + '/Materials'
SL = K.ASSETS + '/Terrain/Textures/Slices'
AT = unreal.AssetToolsHelpers.get_asset_tools()
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty
COT = unreal.CustomMaterialOutputType
L = K.L

TRI = r"""
float3 n = pow(abs(N), 4.0); n /= max(dot(n, 1.0), 1e-4);
float3 p = W * 0.01 * S;
float2 ux = p.yz, uy = p.xz, uz = p.xy;
float3 a = Alb.Sample(AlbSampler, ux).rgb * n.x + Alb.Sample(AlbSampler, uy).rgb * n.y + Alb.Sample(AlbSampler, uz).rgb * n.z;
float4 r = Nrao.Sample(NraoSampler, ux) * n.x + Nrao.Sample(NraoSampler, uy) * n.y + Nrao.Sample(NraoSampler, uz) * n.z;
float lum = dot(a, float3(0.3, 0.59, 0.11));
a = lerp(lum.xxx, a, Sat) * Tint.rgb;
Rough = saturate(r.b * RoughMul + RoughAdd);
AO = lerp(1.0, r.a, 0.6);
return a;
"""


def build_base():
    path = MDIR + '/M_Town_Tri'
    if K.eal.does_asset_exist(path):
        K.eal.delete_asset(path)
    m = AT.create_asset('M_Town_Tri', MDIR, unreal.Material, unreal.MaterialFactoryNew())
    m.set_editor_property('used_with_nanite', True)
    m.set_editor_property('used_with_instanced_static_meshes', True)

    def sp(name, val, x, y):
        s = MEL.create_material_expression(m, unreal.MaterialExpressionScalarParameter, x, y)
        s.set_editor_property('parameter_name', name); s.set_editor_property('default_value', val)
        return s

    def vp(name, val, x, y):
        s = MEL.create_material_expression(m, unreal.MaterialExpressionVectorParameter, x, y)
        s.set_editor_property('parameter_name', name); s.set_editor_property('default_value', unreal.LinearColor(*val))
        return s

    def tp(name, tex, st, x, y):
        t = MEL.create_material_expression(m, unreal.MaterialExpressionTextureObjectParameter, x, y)
        t.set_editor_property('parameter_name', name); t.set_editor_property('texture', unreal.load_asset(tex))
        t.set_editor_property('sampler_type', st)
        return t
    alb = tp('Tex_Alb', SL + '/T_TownAlb_5', unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -1400, -200)
    nra = tp('Tex_Nrao', SL + '/T_TownNrao_5', unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR, -1400, 100)
    wp = MEL.create_material_expression(m, unreal.MaterialExpressionWorldPosition, -1400, 400)
    nn = MEL.create_material_expression(m, unreal.MaterialExpressionVertexNormalWS, -1400, 550)
    sc = sp('Scale', 0.5, -1400, 700)
    tint = vp('Tint', (1, 1, 1, 1), -1400, 850)
    sat = sp('Sat', 1.0, -1400, 1000)
    rm = sp('RoughMul', 1.0, -1400, 1100)
    ra = sp('RoughAdd', 0.0, -1400, 1200)
    cu = MEL.create_material_expression(m, unreal.MaterialExpressionCustom, -900, 200)
    cu.set_editor_property('code', TRI); cu.set_editor_property('description', 'TownTri')
    cu.set_editor_property('output_type', COT.CMOT_FLOAT3)
    ins = [('Alb', alb), ('Nrao', nra), ('W', wp), ('N', nn), ('S', sc), ('Tint', tint), ('Sat', sat), ('RoughMul', rm), ('RoughAdd', ra)]
    cis = []
    for n, _ in ins:
        ci = unreal.CustomInput(); ci.set_editor_property('input_name', n); cis.append(ci)
    cu.set_editor_property('inputs', cis)
    outs = []
    for n in ('Rough', 'AO'):
        co = unreal.CustomOutput(); co.set_editor_property('output_name', n); co.set_editor_property('output_type', COT.CMOT_FLOAT1)
        outs.append(co)
    cu.set_editor_property('additional_outputs', outs)
    for n, e in ins:
        MEL.connect_material_expressions(e, '', cu, n)
    MEL.connect_material_property(cu, '', MP.MP_BASE_COLOR)
    MEL.connect_material_property(cu, 'Rough', MP.MP_ROUGHNESS)
    MEL.connect_material_property(cu, 'AO', MP.MP_AMBIENT_OCCLUSION)
    met = sp('Metallic', 0.0, -600, 600)
    MEL.connect_material_property(met, '', MP.MP_METALLIC)
    em = vp('Emissive', (0, 0, 0, 1), -600, 750)
    MEL.connect_material_property(em, '', MP.MP_EMISSIVE_COLOR)
    MEL.recompile_material(m)
    K.save_asset(m)
    st = MEL.get_statistics(m)
    L('TOWNM base ps=%s samplers=%s' % (st.num_pixel_shader_instructions, st.num_samplers))
    return m


# name -> slice index, scale (1/m), tint, saturation, rough mul/add, metallic, emissive
MATS = {
    'MI_Town_Stone_Granite':    (5, 0.45, (1.65, 1.62, 1.58), 0.3, 0.9, 0.05, 0.0, None),
    'MI_Town_Stone_GraniteDark': (5, 0.45, (0.95, 0.95, 0.95), 0.3, 0.8, 0.05, 0.0, None),
    'MI_Town_Stone_Limestone':  (6, 0.30, (1.35, 1.28, 1.12), 0.4, 1.0, 0.05, 0.0, None),
    'MI_Town_Concrete_Plain':   (6, 0.35, (1.05, 1.03, 1.0), 0.5, 1.0, 0.05, 0.0, None),
    'MI_Town_Masonry_Render':   (6, 0.25, (1.45, 1.36, 1.15), 0.5, 1.0, 0.1, 0.0, None),
    'MI_Town_Steel_Dark':       (5, 1.00, (0.16, 0.16, 0.17), 0.0, 0.5, 0.1, 0.9, None),
    'MI_Town_Steel_Green':      (5, 1.00, (0.10, 0.20, 0.14), 0.4, 0.5, 0.15, 0.6, None),
    'MI_Town_Brass_Gilt':       (5, 1.00, (0.85, 0.62, 0.25), 1.0, 0.3, 0.05, 1.0, None),
    'MI_Town_Glass_ClockFace':  (6, 1.00, (2.2, 2.15, 2.0), 0.0, 0.2, 0.05, 0.0, (0.06, 0.06, 0.055)),
    'MI_Town_Wood_Panel':       ('wood', 0.45, (1.55, 1.25, 0.95), 0.8, 0.9, 0.05, 0.0, None),
    'MI_Town_Wood_Table':       ('wood', 0.60, (1.15, 0.9, 0.7), 0.9, 0.7, 0.0, 0.0, None),
    'MI_Town_Fabric_Red':       (6, 0.80, (0.55, 0.08, 0.07), 1.0, 1.0, 0.1, 0.0, None),
    'MI_Town_Fabric_Blue':      (6, 0.80, (0.08, 0.14, 0.42), 1.0, 1.0, 0.1, 0.0, None),
    'MI_Town_Fabric_White':     (6, 0.80, (1.6, 1.58, 1.5), 0.0, 1.0, 0.1, 0.0, None),
    'MI_Town_Fabric_Ochre':     (6, 0.80, (1.1, 0.75, 0.2), 1.0, 1.0, 0.1, 0.0, None),
    'MI_Town_Fabric_Green':     (6, 0.80, (0.15, 0.4, 0.18), 1.0, 1.0, 0.1, 0.0, None),
    'MI_Town_Paper_Notice':     (6, 1.00, (1.9, 1.85, 1.7), 0.0, 1.0, 0.2, 0.0, None),
    'MI_Town_Steel_Shutter':    (5, 0.70, (0.55, 0.56, 0.58), 0.2, 0.6, 0.1, 0.8, None),
}


def build_extra():
    """extra (non-landscape) slices from data/slices_extra: T_TownAlb_<name> (sRGB) / T_TownNrao_<name> (linear)"""
    import glob, os
    for f in sorted(glob.glob(K.DATA + '/slices_extra/*.png')):
        tag, name = os.path.basename(f)[:-4].split('_', 1)
        t = unreal.AssetImportTask()
        t.filename = f; t.destination_path = SL; t.destination_name = 'T_Town%s_%s' % (tag.capitalize(), name)
        t.automated = True; t.save = False; t.replace_existing = True
        AT.import_asset_tasks([t])
        tx = unreal.load_asset(SL + '/' + t.destination_name)
        tx.set_editor_property('srgb', tag == 'alb')
        tx.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_DEFAULT)
        K.save_asset(tx)
        L('TOWNM extra slice %s' % t.destination_name)


def build_mis(base):
    out = {}
    for name, (sl, sc, tint, sat, rm, ra, met, em) in MATS.items():
        path = MDIR + '/' + name
        mi = unreal.load_asset(path) if K.eal.does_asset_exist(path) else \
            AT.create_asset(name, MDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
        MEL.set_material_instance_parent(mi, base)
        MEL.set_material_instance_texture_parameter_value(mi, 'Tex_Alb', unreal.load_asset(SL + '/T_TownAlb_%s' % sl))
        MEL.set_material_instance_texture_parameter_value(mi, 'Tex_Nrao', unreal.load_asset(SL + '/T_TownNrao_%s' % sl))
        MEL.set_material_instance_scalar_parameter_value(mi, 'Scale', sc)
        MEL.set_material_instance_vector_parameter_value(mi, 'Tint', unreal.LinearColor(tint[0], tint[1], tint[2], 1))
        MEL.set_material_instance_scalar_parameter_value(mi, 'Sat', sat)
        MEL.set_material_instance_scalar_parameter_value(mi, 'RoughMul', rm)
        MEL.set_material_instance_scalar_parameter_value(mi, 'RoughAdd', ra)
        MEL.set_material_instance_scalar_parameter_value(mi, 'Metallic', met)
        if em:
            MEL.set_material_instance_vector_parameter_value(mi, 'Emissive', unreal.LinearColor(em[0], em[1], em[2], 1))
        K.save_asset(mi)
        out[name] = path
    L('TOWNM %d instances' % len(out))


def build_print():
    """printed matter (UV-mapped on /Engine/BasicShapes/Plane): M_Town_Print + MI_Town_Paper_CurfewNotice / _FairPoster"""
    texs = {}
    for nm, fn in (('T_Town_CurfewNotice', 'notice.png'), ('T_Town_FairPoster', 'fair_poster.png')):
        t = unreal.AssetImportTask()
        t.filename = K.DATA + '/' + fn; t.destination_path = MDIR; t.destination_name = nm
        t.automated = True; t.save = False; t.replace_existing = True
        AT.import_asset_tasks([t])
        tex = unreal.load_asset(MDIR + '/' + nm)
        K.save_asset(tex)
        texs[nm] = tex
    path = MDIR + '/M_Town_Print'
    if K.eal.does_asset_exist(path):
        K.eal.delete_asset(path)
    m = AT.create_asset('M_Town_Print', MDIR, unreal.Material, unreal.MaterialFactoryNew())
    m.set_editor_property('two_sided', True)
    ts = MEL.create_material_expression(m, unreal.MaterialExpressionTextureSampleParameter2D, -600, 0)
    ts.set_editor_property('parameter_name', 'Tex'); ts.set_editor_property('texture', texs['T_Town_CurfewNotice'])
    MEL.connect_material_property(ts, 'RGB', MP.MP_BASE_COLOR)
    r = MEL.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -600, 300)
    r.set_editor_property('parameter_name', 'Rough'); r.set_editor_property('default_value', 0.75)
    MEL.connect_material_property(r, '', MP.MP_ROUGHNESS)
    MEL.recompile_material(m)
    K.save_asset(m)
    for nm, tn in (('MI_Town_Paper_CurfewNotice', 'T_Town_CurfewNotice'), ('MI_Town_Paper_FairPoster', 'T_Town_FairPoster')):
        p = MDIR + '/' + nm
        mi = unreal.load_asset(p) if K.eal.does_asset_exist(p) else \
            AT.create_asset(nm, MDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
        MEL.set_material_instance_parent(mi, m)
        MEL.set_material_instance_texture_parameter_value(mi, 'Tex', texs[tn])
        K.save_asset(mi)
    L('TOWNM print materials ok')


# debug: the engine cloud material's parameter names (build_light cloud MIs)
cl = unreal.load_asset('/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst')
if cl:
    L('TOWNM cloud scalars %s' % MEL.get_scalar_parameter_names(cl))
    L('TOWNM cloud vectors %s' % MEL.get_vector_parameter_names(cl))
base = build_base()
build_extra()
build_mis(base)
build_print()
L('TOWNM_DONE')
