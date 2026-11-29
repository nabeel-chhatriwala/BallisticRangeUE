# VEG2: put ue_scripts/veg2/terrain_custom_v2.hlsl (terrain agent's terrain_custom.hlsl + VEG2 changes) into the main Custom
# node of M_RangeLandscape and M_RangeLandscape_Hole (found as the node feeding Base Color).   run.sh gpu apply_terrain_hlsl.py
import sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/veg2")
from v2lib import *

CODE = open(HERE + "/terrain_custom_v2.hlsl").read()
for mp in (MAT + "/M_RangeLandscape", MAT + "/M_RangeLandscape_Hole"):
    m = load(mp)
    cu = MEL.get_material_property_input_node(m, MP.MP_BASE_COLOR)
    L("VEG2T %s base node %s" % (mp, cu.get_class().get_name() if cu else None))
    if not isinstance(cu, unreal.MaterialExpressionCustom):
        continue
    cu.set_editor_property("code", CODE)
    MEL.recompile_material(m)
    save(m)
    st = MEL.get_statistics(m)
    L("VEG2T %s updated ps=%s" % (mp, st.num_pixel_shader_instructions))
unreal.RangeTerrainEditorLibrary.finish_all_compilation()
L("VEG2T DONE")
