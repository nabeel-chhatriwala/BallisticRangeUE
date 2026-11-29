# Step 1 of the UE terrain port: textures + landscape materials.   ue-py-gpu build_terrain_assets.py
#   /Game/Range/Terrain/Textures/Slices/T_alb_<i>, T_nrao_<i>  (8 layer slices, from prep_terrain.py)
#   /Game/Range/Terrain/Textures/TA_TerrainAlbedoH (sRGB, A = height), TA_TerrainNRAO (linear: normal xy, rough, ao)
#   /Game/Range/Terrain/Textures/T_CanopyMask
#   /Game/Imported/Range/Splat/* fixed: sRGB off, uncompressed, clamp (they are data)
#   /Game/Range/Materials/M_RangeLandscape (opaque), M_RangeLandscape_Hole (masked: clips the near-landscape rect)
import os, unreal

HERE = 'C:/Users/confido_employee/ue_scripts/terrain'
DATA = HERE + '/data'
TEX = '/Game/Range/Terrain/Textures'
MATS = '/Game/Range/Materials'
at = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary
log = unreal.log


def import_tex(src, dest, name):
    t = unreal.AssetImportTask()
    t.filename = src; t.destination_path = dest; t.destination_name = name
    t.automated = True; t.save = False; t.replace_existing = True
    at.import_asset_tasks([t])
    return unreal.load_asset(dest + '/' + name)


# ---------------------------------------------------------------- layer slices -> Texture2DArrays
slices = {'alb': [], 'nrao': []}
for tag in ('alb', 'nrao'):
    for i in range(8):
        tx = import_tex('%s/slices/%s_%d.png' % (DATA, tag, i), TEX + '/Slices', 'T_%s_%d' % (tag, i))
        tx.set_editor_property('srgb', tag == 'alb')
        tx.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_DEFAULT)
        slices[tag].append(tx)
lib = unreal.RangeTerrainEditorLibrary
ta_alb = lib.create_texture_array(slices['alb'], TEX + '/TA_TerrainAlbedoH', True, False)
ta_nrao = lib.create_texture_array(slices['nrao'], TEX + '/TA_TerrainNRAO', False, True)
log('TERRAIN arrays %s %s' % (ta_alb, ta_nrao))

# ---------------------------------------------------------------- data textures
can = import_tex(DATA + '/canopy.png', TEX, 'T_CanopyMask')
splats = {}
for n in ('splat_near', 'splat_mid', 'splat_far', 'splat2_near', 'splat2_mid'):
    splats[n] = unreal.load_asset('/Game/Imported/Range/Splat/' + n)
for tx in list(splats.values()) + [can]:
    tx.set_editor_property('srgb', False)
    tx.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
    tx.set_editor_property('address_x', unreal.TextureAddress.TA_CLAMP)
    tx.set_editor_property('address_y', unreal.TextureAddress.TA_CLAMP)
    tx.set_editor_property('lod_group', unreal.TextureGroup.TEXTUREGROUP_WORLD)
    tx.set_editor_property('never_stream', True)


# ---------------------------------------------------------------- materials
CODE = open(HERE + '/terrain_custom.hlsl').read()
HOLE_RECT = (-128.0, -232.0, 126.0, 22.0)     # godot x0, z0, x1, z1 of the near landscape (prep_terrain.py)


def build_material(name, hole):
    path = MATS + '/' + name
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    mat = at.create_asset(name, MATS, unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property('tangent_space_normal', False)
    if hole:
        mat.set_editor_property('blend_mode', unreal.BlendMode.BLEND_MASKED)
        mat.set_editor_property('opacity_mask_clip_value', 0.5)
    X = -1400
    cu = mel.create_material_expression(mat, unreal.MaterialExpressionCustom, -500, 0)
    cu.set_editor_property('code', CODE)
    cu.set_editor_property('description', 'RangeTerrain (terrain.gdshader port)')
    cu.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    names = ['WPos', 'CamPos', 'VNrm', 'Berm', 'HoleRect', 'Alb', 'Nrao', 'SN', 'SM', 'SF', 'S2N', 'S2M', 'Can']
    ins = []
    for n in names:
        ci = unreal.CustomInput(); ci.set_editor_property('input_name', n); ins.append(ci)
    cu.set_editor_property('inputs', ins)
    outs = []
    for n, t in (('Rough', unreal.CustomMaterialOutputType.CMOT_FLOAT1), ('Spec', unreal.CustomMaterialOutputType.CMOT_FLOAT1),
                 ('AOut', unreal.CustomMaterialOutputType.CMOT_FLOAT1), ('NrmWS', unreal.CustomMaterialOutputType.CMOT_FLOAT3),
                 ('Mask', unreal.CustomMaterialOutputType.CMOT_FLOAT1)):
        co = unreal.CustomOutput(); co.set_editor_property('output_name', n); co.set_editor_property('output_type', t); outs.append(co)
    cu.set_editor_property('additional_outputs', outs)
    # re-apply so the pins exist (PostEditChange rebuilds outputs)
    y = -600
    wp = mel.create_material_expression(mat, unreal.MaterialExpressionWorldPosition, X, y); y += 80
    cp = mel.create_material_expression(mat, unreal.MaterialExpressionCameraPositionWS, X, y); y += 80
    vn = mel.create_material_expression(mat, unreal.MaterialExpressionVertexNormalWS, X, y); y += 80
    hr = mel.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, X, y); y += 160
    hr.set_editor_property('parameter_name', 'HoleRect')
    r = HOLE_RECT if hole else (0.0, 0.0, -1.0, 0.0)
    hr.set_editor_property('default_value', unreal.LinearColor(r[0], r[1], r[2], r[3]))
    mel.connect_material_expressions(wp, '', cu, 'WPos')
    bm = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, X, y); y += 80
    bm.set_editor_property('parameter_name', 'Berm')
    bm.set_editor_property('default_value', 0.0)
    mel.connect_material_expressions(bm, '', cu, 'Berm')
    mel.connect_material_expressions(cp, '', cu, 'CamPos')
    mel.connect_material_expressions(vn, '', cu, 'VNrm')
    ap = mel.create_material_expression(mat, unreal.MaterialExpressionAppendVector, X + 200, y - 160)
    mel.connect_material_expressions(hr, '', ap, 'A')
    mel.connect_material_expressions(hr, 'A', ap, 'B')
    mel.connect_material_expressions(ap, '', cu, 'HoleRect')
    texs = [('Alb', ta_alb, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR),
            ('Nrao', ta_nrao, unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR),
            ('SN', splats['splat_near'], unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR),
            ('SM', splats['splat_mid'], unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR),
            ('SF', splats['splat_far'], unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR),
            ('S2N', splats['splat2_near'], unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR),
            ('S2M', splats['splat2_mid'], unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR),
            ('Can', can, unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)]
    for n, tex, st in texs:
        to = mel.create_material_expression(mat, unreal.MaterialExpressionTextureObjectParameter, X, y); y += 140
        to.set_editor_property('parameter_name', 'Tex_' + n)
        to.set_editor_property('texture', tex)
        to.set_editor_property('sampler_type', st)
        mel.connect_material_expressions(to, '', cu, n)
    mel.connect_material_property(cu, '', unreal.MaterialProperty.MP_BASE_COLOR)
    mel.connect_material_property(cu, 'Rough', unreal.MaterialProperty.MP_ROUGHNESS)
    mel.connect_material_property(cu, 'Spec', unreal.MaterialProperty.MP_SPECULAR)
    mel.connect_material_property(cu, 'AOut', unreal.MaterialProperty.MP_AMBIENT_OCCLUSION)
    mel.connect_material_property(cu, 'NrmWS', unreal.MaterialProperty.MP_NORMAL)
    if hole:
        mel.connect_material_property(cu, 'Mask', unreal.MaterialProperty.MP_OPACITY_MASK)
        # Landscape only writes visibility (hole) data for components whose hole material has this node; the actual
        # clip is the exact world-space rect (Mask) so the hole edge lands on the main landscape's 2 m quad edges.
        mel.create_material_expression(mat, unreal.MaterialExpressionLandscapeVisibilityMask, -500, 500)
    mel.recompile_material(mat)
    mel.layout_material_expressions(mat)
    log('TERRAIN material %s expressions=%d' % (path, mel.get_num_material_expressions(mat)))
    return mat


m_main = build_material('M_RangeLandscape', False)
m_hole = build_material('M_RangeLandscape_Hole', True)
# berm meshes (terrain.glb B_*): same shader, berm_mode = 1
mi_path = MATS + '/MI_RangeBerm'
if eal.does_asset_exist(mi_path):
    eal.delete_asset(mi_path)
mi_berm = at.create_asset('MI_RangeBerm', MATS, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
mel.set_material_instance_parent(mi_berm, m_main)
mel.set_material_instance_scalar_parameter_value(mi_berm, 'Berm', 1.0)
unreal.RangeTerrainEditorLibrary.finish_all_compilation()
eal.save_directory('/Game/Range/Terrain', only_if_is_dirty=False, recursive=True)
eal.save_loaded_asset(m_main, False)
eal.save_loaded_asset(m_hole, False)
eal.save_loaded_asset(mi_berm, False)
eal.save_directory('/Game/Imported/Range/Splat', only_if_is_dirty=False, recursive=True)
log('TERRAIN_ASSETS_DONE')
