# ENV2: forest colour variety: widen the per-instance colour variation (VarA..VarB lerp by PerInstanceRandom in M_BR_Foliage) of the
# tree / shrub leaf MIs (the band MIs *_b0/_b1/_b2 inherit), species-specific hue so conifers / broadleaf / shrubs separate at range.
#   run.sh cpu tune_forest.py
import sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *

VAR = {   # species prefix: (VarA, VarB)
    "fir": ((0.74, 0.84, 0.80, 1), (1.08, 1.06, 0.92, 1)),     # blue-green .. warm olive
    "pine": ((0.80, 0.86, 0.74, 1), (1.16, 1.10, 0.86, 1)),
    "broad": ((0.78, 0.88, 0.68, 1), (1.24, 1.14, 0.80, 1)),   # dark lush .. yellowing
    "shrub": ((0.80, 0.86, 0.72, 1), (1.20, 1.10, 0.84, 1)),
    "sapling": ((0.78, 0.86, 0.78, 1), (1.12, 1.08, 0.90, 1)),
}
n = 0
for a in eal.list_assets("/Game/Range/Content/MI", recursive=False, include_folder=False):
    nm = a.split("/")[-1].split(".")[0]
    if not nm.startswith("MI_BR_Veg_") or nm[-3:] in ("_b0", "_b1", "_b2"):
        continue
    sp = nm[len("MI_BR_Veg_"):]
    key = next((k for k in VAR if sp.startswith(k)), None)
    if key is None:
        continue
    mi = load(a.split(".")[0])
    MEL.set_material_instance_vector_parameter_value(mi, "VarA", unreal.LinearColor(*VAR[key][0]))
    MEL.set_material_instance_vector_parameter_value(mi, "VarB", unreal.LinearColor(*VAR[key][1]))
    MEL.update_material_instance(mi)
    save(mi)
    n += 1
    L("ENV2F %s -> %s" % (nm, key))
L("ENV2F DONE %d MIs" % n)
