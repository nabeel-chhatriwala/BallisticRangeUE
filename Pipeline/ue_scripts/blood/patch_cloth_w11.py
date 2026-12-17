# W11 BLOOD: swap ONLY the custom-node code of MF_BRB_ClothLayers (graph, pins and GUIDs untouched: callers keep their links;
# see patch_mf_code.py). Env BRB_CLOTH_CODE=w11 (default: HLSL_CLOTH of build_blood_content.py, W11 + W5 branches selected by the
# BloodMask alpha) or =w5 (rollback: the exact W5 code saved in ~/.cache/ue_destruction/wave11/blood/orig/HLSL_CLOTH_W5.txt).
# The previous code is written to C:/Users/confido_employee/ue_scripts/blood/qc11/cloth_code_before.hlsl first.
import os
os.environ["BRB_ONLY"] = "__none__"
src = open("C:/Users/confido_employee/ue_scripts/blood/build_blood_content.py").read()
g = {"__name__": "brb_helpers"}
exec(compile(src, "build_blood_content.py", "exec"), g)
unreal = g["unreal"]; MEL = g["MEL"]; eal = g["eal"]; L = g["L"]
which = os.environ.get("BRB_CLOTH_CODE", "w11")
if which == "w5":
    w5 = open("C:/Users/confido_employee/ue_scripts/blood/qc11/HLSL_CLOTH_W5.py").read()
    gg = {"HLSL_AGE": g["HLSL_AGE"]}
    exec(w5, gg)
    code = gg["HLSL_CLOTH"]
else:
    code = g["HLSL_CLOTH"]
p = "/Game/BRHuman/Blood/MF_BRB_ClothLayers"
f = eal.load_asset(p)
n = 0
if not f:
    L("BRB W11 patch: MF missing")
else:
    for e in MEL.get_material_function_expressions(f):
        if isinstance(e, unreal.MaterialExpressionCustom):
            old = e.get_editor_property("code")
            os.makedirs("C:/Users/confido_employee/ue_scripts/blood/qc11", exist_ok=True)
            open("C:/Users/confido_employee/ue_scripts/blood/qc11/cloth_code_before.hlsl", "w").write(old)
            ins = [i.get_editor_property("input_name") for i in e.get_editor_property("inputs")]
            L("BRB W11 patch: custom node inputs %s (old code %d chars, new %d chars, %s)" % (ins, len(old), len(code), which))
            e.set_editor_property("code", code)
            n += 1
    if n == 1:
        MEL.update_material_function(f)
        if eal.save_asset(p, only_if_is_dirty=False):
            L("BRB W11 patch DONE (%s)" % which)
        else:
            L("BRB W11 patch: save FAILED (file locked?)")
    else:
        L("BRB W11 patch: %d custom nodes: NOT patched" % n)
