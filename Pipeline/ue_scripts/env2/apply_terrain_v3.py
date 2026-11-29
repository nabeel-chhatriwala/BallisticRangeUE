# ENV2: terrain material v3 = ue_scripts/env2/terrain_custom_v3.hlsl in the main Custom node of M_RangeLandscape(+_Hole), plus a
# new Custom input "Env" <- Tex_Env (T_Env2_NearMask from prep_envmask.py).  Backs up both materials once to Env2/Backup.
# run.sh gpu apply_terrain_v3.py
import os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *

TEXP = ROOT + "/Textures/T_Env2_NearMask"
src = "C:/Users/confido_employee/ue_assets_env2/packed_data/T_Env2_NearMask.png"
t = unreal.AssetImportTask()
t.filename = src; t.destination_path = ROOT + "/Textures"; t.automated = True; t.save = False; t.replace_existing = True
AT.import_asset_tasks([t])
tx = load(TEXP)
tx.set_editor_property("srgb", False)
tx.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
tx.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
tx.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
tx.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
save(tx)
L("ENV2T texture %s" % tx.get_path_name())

CODE = open(HERE + "/terrain_custom_v3.hlsl").read()
if os.environ.get("ENV2_HLSL"):
    CODE = open(HERE + "/" + os.environ["ENV2_HLSL"]).read()
for name in ("M_RangeLandscape", "M_RangeLandscape_Hole"):
    mp = MAT + "/" + name
    bk = ROOT + "/Backup/" + name + "_preENV2"
    if not eal.does_asset_exist(bk):
        eal.duplicate_asset(mp, bk)
        L("ENV2T backup %s" % bk)
    m = load(mp)
    cu = MEL.get_material_property_input_node(m, MP.MP_BASE_COLOR)
    if not isinstance(cu, unreal.MaterialExpressionCustom):
        L("ENV2T %s: no custom node" % mp); continue
    ins = list(cu.get_editor_property("inputs"))
    names = [str(i.get_editor_property("input_name")) for i in ins]
    if "Env" not in names:
        srcs = MEL.get_inputs_for_material_expression(m, cu)
        L("ENV2T %s inputs %s <- %s" % (name, names, [s_.get_name() if s_ else None for s_ in srcs]))
        ci = unreal.CustomInput(); ci.set_editor_property("input_name", "Env")
        ins.append(ci)
        cu.set_editor_property("inputs", ins)
        # re-wire everything (re-setting the input array can drop the existing links)
        for n_, s_ in zip(names, srcs):
            if s_ is not None:
                MEL.connect_material_expressions(s_, "", cu, n_)
        to = MEL.create_material_expression(m, unreal.MaterialExpressionTextureObjectParameter, -1400, 1400)
        to.set_editor_property("parameter_name", "Tex_Env")
        to.set_editor_property("texture", tx)
        to.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
        MEL.connect_material_expressions(to, "", cu, "Env")
    cu.set_editor_property("code", CODE)
    MEL.recompile_material(m)
    save(m)
    srcs = MEL.get_inputs_for_material_expression(m, cu)
    L("ENV2T %s inputs now %s" % (name, [s_.get_name() if s_ else None for s_ in srcs]))
    st = MEL.get_statistics(m)
    L("ENV2T %s updated ps=%s" % (mp, st.num_pixel_shader_instructions))
unreal.RangeTerrainEditorLibrary.finish_all_compilation()
L("ENV2T DONE")
