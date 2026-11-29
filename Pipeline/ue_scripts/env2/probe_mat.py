import sys; sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
import unreal
from env2lib import *
for mp in ("/Game/Range/Materials/M_RangeLandscape", "/Game/Range/Content/Env2/Backup/M_RangeLandscape_preENV2", "/Game/Range/Materials/M_RangeLandscape_Hole"):
    m = load(mp)
    try:
        ex = MEL.get_material_expressions(m)
    except Exception as e:
        L("ENV2M no collection %s" % e); continue
    L("ENV2M %s n=%d" % (mp, len(ex)))
    for e in ex:
        if isinstance(e, (unreal.MaterialExpressionLandscapeGrassOutput, unreal.MaterialExpressionCustom)):
            ins = MEL.get_inputs_for_material_expression(m, e)
            d = e.get_editor_property("description") if isinstance(e, unreal.MaterialExpressionCustom) else ""
            L("ENV2M   %s '%s' <- %s" % (e.get_name(), d, [i.get_name() if i else None for i in ins]))
            if isinstance(e, unreal.MaterialExpressionLandscapeGrassOutput):
                L("ENV2M   grass types %s" % [(g.get_editor_property('name'), g.get_editor_property('grass_type')) for g in e.get_editor_property('grass_types')])
