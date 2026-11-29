# ENV2: Nanite tessellation displacement on M_RangeLandscape (near landscape when Nanite + Nanite berm meshes).
#   Custom "ENV2 displacement" (terrain_disp.hlsl) -> Displacement; material Enable Tessellation, magnitude MAG cm, centre 0.5.
#   ENV2_DISP=off removes it again (disconnects + tessellation off).   run.sh gpu apply_disp.py
import os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *
OFF = os.environ.get("ENV2_DISP", "on") == "off"
MAGCM = 12.0
CODE = open(HERE + "/terrain_disp.hlsl").read()
m = load(MAT + "/M_RangeLandscape")
ex = MEL.get_material_expressions(m)
old = [e for e in ex if isinstance(e, unreal.MaterialExpressionCustom) and e.get_editor_property("description") == "ENV2 displacement"]
for e in old:
    MEL.delete_material_expression(m, e)
if OFF:
    unreal.RangeEnv2Library.connect_material_displacement(m, None)
def param(cls, name):
    for e in ex:
        if isinstance(e, cls) and str(e.get_editor_property("parameter_name")) == name:
            return e
    return None
if not OFF:
    berm = param(unreal.MaterialExpressionScalarParameter, "Berm")
    ins = [("WPos", MEL.create_material_expression(m, unreal.MaterialExpressionWorldPosition, -1400, 2400), ""),
           ("CamPos", MEL.create_material_expression(m, unreal.MaterialExpressionCameraPositionWS, -1400, 2460), ""),
           ("Berm", berm, ""), ("Alb", param(unreal.MaterialExpressionTextureObjectParameter, "Tex_Alb"), ""),
           ("SN", param(unreal.MaterialExpressionTextureObjectParameter, "Tex_SN"), ""),
           ("S2N", param(unreal.MaterialExpressionTextureObjectParameter, "Tex_S2N"), ""),
           ("Env", param(unreal.MaterialExpressionTextureObjectParameter, "Tex_Env"), "")]
    L("ENV2DSP inputs %s" % [(n, e.get_name() if e else None) for n, e, _ in ins])
    cu = MEL.create_material_expression(m, unreal.MaterialExpressionCustom, -900, 2400)
    cu.set_editor_property("code", CODE)
    cu.set_editor_property("description", "ENV2 displacement")
    cu.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    cis = []
    for n, _, _ in ins:
        ci = unreal.CustomInput(); ci.set_editor_property("input_name", n); cis.append(ci)
    cu.set_editor_property("inputs", cis)
    for n, e, pin in ins:
        MEL.connect_material_expressions(e, pin, cu, n)
    ok = unreal.RangeEnv2Library.connect_material_displacement(m, cu)
    L("ENV2DSP connected displacement %s" % ok)
m.set_editor_property("enable_tessellation", not OFF)
ds = m.get_editor_property("displacement_scaling")
ds.set_editor_property("magnitude", MAGCM)
ds.set_editor_property("center", 0.5)
m.set_editor_property("displacement_scaling", ds)
MEL.recompile_material(m)
save(m)
L("ENV2DSP tess=%s scaling=%s" % (m.get_editor_property("enable_tessellation"), m.get_editor_property("displacement_scaling")))
unreal.RangeTerrainEditorLibrary.finish_all_compilation()
L("ENV2DSP DONE")
