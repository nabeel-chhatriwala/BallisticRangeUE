# ENV2: grass HLSL (grass_env2.py) into M_BR_Grass ("BR grass colour") and M_RangeLandscape(+_Hole) ("BR grass weights"),
# each Custom gets an extra input Env <- Tex_Env (T_Env2_NearMask).  Also re-applies terrain_custom_v3.hlsl (terrain v3).
# run.sh gpu apply_grass_env2.py
import os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *
from grass_env2 import GRASS_COL_ENV2, GRASS_WEIGHTS_ENV2

tx = load(ROOT + "/Textures/T_Env2_NearMask")
TERR = open(HERE + "/terrain_custom_v3.hlsl").read()


def find_custom(m, desc):
    for e in MEL.get_material_expressions(m) or []:
        if isinstance(e, unreal.MaterialExpressionCustom) and e.get_editor_property("description") == desc:
            return e
    return None


def env_param(m, x, y):
    for e in MEL.get_material_expressions(m) or []:
        if isinstance(e, unreal.MaterialExpressionTextureObjectParameter) and str(e.get_editor_property("parameter_name")) == "Tex_Env":
            return e
    to = MEL.create_material_expression(m, unreal.MaterialExpressionTextureObjectParameter, x, y)
    to.set_editor_property("parameter_name", "Tex_Env")
    to.set_editor_property("texture", tx)
    to.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    return to


def add_env_input(m, cu, x, y):
    ins = list(cu.get_editor_property("inputs"))
    names = [str(i.get_editor_property("input_name")) for i in ins]
    if "Env" in names:
        return
    srcs = MEL.get_inputs_for_material_expression(m, cu)
    ci = unreal.CustomInput(); ci.set_editor_property("input_name", "Env")
    ins.append(ci)
    cu.set_editor_property("inputs", ins)
    for n_, s_ in zip(names, srcs):
        if s_ is not None:
            MEL.connect_material_expressions(s_, "", cu, n_)
    MEL.connect_material_expressions(env_param(m, x, y), "", cu, "Env")


# grass blades
m = load(MAT + "/M_BR_Grass")
cu = find_custom(m, "BR grass colour")
add_env_input(m, cu, -1300, 400)
cu.set_editor_property("code", GRASS_COL_ENV2)
MEL.recompile_material(m)
save(m)
st = MEL.get_statistics(m)
L("ENV2G M_BR_Grass vs=%s ps=%s inputs=%s" % (st.num_vertex_shader_instructions, st.num_pixel_shader_instructions,
                                              [s_.get_name() if s_ else None for s_ in MEL.get_inputs_for_material_expression(m, cu)]))
# landscape grass weights + terrain v3 code
for name in ("M_RangeLandscape", "M_RangeLandscape_Hole"):
    m = load(MAT + "/" + name)
    cu = find_custom(m, "BR grass weights")
    add_env_input(m, cu, -1700, 2600)
    cu.set_editor_property("code", GRASS_WEIGHTS_ENV2)
    tc = MEL.get_material_property_input_node(m, MP.MP_BASE_COLOR)
    tc.set_editor_property("code", TERR)
    MEL.recompile_material(m)
    save(m)
    L("ENV2G %s weights inputs=%s" % (name, [s_.get_name() if s_ else None for s_ in MEL.get_inputs_for_material_expression(m, cu)]))
unreal.RangeTerrainEditorLibrary.finish_all_compilation()
L("ENV2G DONE")
