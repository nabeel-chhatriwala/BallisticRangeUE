# Import colour-grade LUT PNGs as UE LUT textures (HC_GRADE). ue-py lut_import.py
# Reads ue_scripts/hillclimb/_args/lut_import.json: [{"src": "C:/.../x.png", "dst": "/Game/Range/Lighting/LUT_BR_x", "srgb": false}]
import json, unreal
L = unreal.log
jobs = json.load(open('C:/Users/confido_employee/ue_scripts/hillclimb/_args/lut_import.json'))
for j in jobs:
    t = unreal.AssetImportTask()
    t.filename = j['src']
    t.destination_path = j['dst'].rsplit('/', 1)[0]
    t.destination_name = j['dst'].rsplit('/', 1)[1]
    t.automated = True; t.save = False; t.replace_existing = True
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([t])
    a = unreal.load_asset(j['dst'])
    a.set_editor_property('lod_group', unreal.TextureGroup.TEXTUREGROUP_COLOR_LOOKUP_TABLE)
    a.set_editor_property('mip_gen_settings', unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
    a.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
    a.set_editor_property('srgb', bool(j.get('srgb', False)))
    a.set_editor_property('filter', unreal.TextureFilter.TF_BILINEAR)
    a.set_editor_property('address_x', unreal.TextureAddress.TA_CLAMP)
    a.set_editor_property('address_y', unreal.TextureAddress.TA_CLAMP)
    a.post_edit_change() if hasattr(a, 'post_edit_change') else None
    ok = unreal.EditorAssetLibrary.save_loaded_asset(a, False)
    L('HCLUT imported %s srgb=%s saved=%s' % (j['dst'], j.get('srgb', False), ok))
L('HCLUT_DONE')
