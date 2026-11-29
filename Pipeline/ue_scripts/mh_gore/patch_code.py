# W9 MHGORE: code-only update of the face / eye layer functions (custom-node HLSL swapped in place: the functions keep
# their input / output GUIDs, so the BR masters keep their links - a rebuilt function would turn every face BLACK).
# Inputs / outputs of the custom nodes must not change (use convert_mh_skin.py mfs=1 for that, with no game running).
import sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/mh_gore")
from mhg_common import *
import mhg_materials as MM

CODE = {"BRMH_Parallax": MM.HLSL_PAR, "BRMH_Normal": MM.HLSL_NRM, "BRMH_Colour": MM.HLSL_COL, "BRMH_Clip": MM.HLSL_CLIP, "BRMH_EyeRed": MM.HLSL_EYE}
n = 0
for path in (MM.MF_FACE, MM.MF_EYE):
    f = eal.load_asset(path)
    if not f:
        log("patch: %s missing" % path)
        continue
    changed = False
    exprs = []
    if hasattr(MEL, "get_material_function_expressions"):
        exprs = list(MEL.get_material_function_expressions(f))
    if not exprs:
        for i in range(16):
            o = unreal.find_object(None, f.get_path_name() + ":MaterialExpressionCustom_%d" % i)
            if o:
                exprs.append(o)
    log("patch: %s has %d custom nodes" % (f.get_name(), len([e for e in exprs if isinstance(e, unreal.MaterialExpressionCustom)])))
    for e in exprs:
        if isinstance(e, unreal.MaterialExpressionCustom):
            d = e.get_editor_property("description")
            if d in CODE and e.get_editor_property("code") != CODE[d]:
                e.set_editor_property("code", CODE[d])
                changed = True
                n += 1
                log("patch: %s.%s code updated" % (f.get_name(), d))
    if changed:
        MEL.update_material_function(f)
        save(f)
log("patch DONE: %d nodes" % n)
