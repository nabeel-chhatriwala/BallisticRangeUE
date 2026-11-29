# W5 BLOODFX: swap ONLY the custom-node code of the shared MFs (graph, pins and GUIDs untouched: callers keep their links).
# Recreating the MF (delete + create) gives new input GUIDs and BLACKENS every caller (happened 15:21, restored 15:39): never again.
import os
os.environ["BRB_ONLY"] = "__none__"
src = open("C:/Users/confido_employee/ue_scripts/blood/build_blood_content.py").read()
g = {"__name__": "brb_helpers"}
exec(compile(src, "build_blood_content.py", "exec"), g)
unreal = g["unreal"]; MEL = g["MEL"]; eal = g["eal"]; L = g["L"]
done = []
for name, code in (("MF_BRB_SkinLayers", g["HLSL_SKIN"]), ("MF_BRB_ClothLayers", g["HLSL_CLOTH"])):
    p = "/Game/BRHuman/Blood/" + name
    f = eal.load_asset(p)
    if not f:
        L("BRB patch: %s missing" % name)
        continue
    n = 0
    for e in MEL.get_material_function_expressions(f):
        if isinstance(e, unreal.MaterialExpressionCustom):
            old = e.get_editor_property("code")
            ins = [i.get_editor_property("input_name") for i in e.get_editor_property("inputs")]
            L("BRB patch: %s custom node inputs %s (old code %d chars)" % (name, ins, len(old)))
            e.set_editor_property("code", code)
            n += 1
    if n == 1:
        MEL.update_material_function(f)
        if eal.save_asset(p, only_if_is_dirty=False):
            done.append(name)
        else:
            L("BRB patch: %s save FAILED (file locked?)" % name)
    else:
        L("BRB patch: %s has %d custom nodes: NOT patched" % (name, n))
L("BRB patch DONE (%s)" % ", ".join(done))
