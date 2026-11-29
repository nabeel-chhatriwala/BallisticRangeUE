# ENV2: full-detail Poly Haven trees as Nanite meshes (leaf geometry + alpha, ~2M tris) for the near / mid tree band.
#   SM_Env2_<id> in /Game/Range/Content/Env2/Trees: leaves -> MI of M_BR_Foliage (packed RGBA leaf texture, wind flutter + branch
#   sway only: the wood keeps its imported glTF materials without WPO, so no trunk sway), Nanite on.
# Env ENV2_PRESERVE=voxel|area|none (Nanite shape preservation).   run.sh cpu prep_tree.py
import os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *

TREES = {"tree_small_02": {"leaves": "T_tree_small_02_leaves_RGBA", "slot": "leaves"}}
PRES = os.environ.get("ENV2_PRESERVE", "none")
FOL = load(MAT + "/M_BR_Foliage")
for tid, cfg in TREES.items():
    src = "%s/PH/%s/%s/StaticMeshes/%s" % (ROOT, tid, tid, tid)
    dst = ROOT + "/Trees/SM_Env2_" + tid
    if not eal.does_asset_exist(dst):
        eal.duplicate_asset(src, dst)
    sm = load(dst)
    b = sm.get_bounding_box()
    hcm = b.max.z - b.min.z
    crown_r = max(b.max.x - b.min.x, b.max.y - b.min.y) * 0.5
    L("ENV2TR %s bounds min=%s max=%s h=%.0f cm crownR=%.0f" % (tid, b.min, b.max, hcm, crown_r))
    nrm = load("%s/PH/%s/%s/Textures/%s_leaves_nor_gl" % (ROOT, tid, tid, tid))
    mi = make_mi("MI_Env2_%s_leaves" % tid, FOL,
                 scalars={"Roughness": 0.55, "Specular": 0.35, "Flutter": 0.8, "FarAlphaBoost": 1.0, "NormalBlend": 0.35, "CrownZ": hcm * 0.62},
                 vectors={"BaseTint": (0.95, 0.97, 0.9, 1), "WindPrm": (hcm, crown_r, 0.0, 5.0), "Crown": (hcm * 0.62, crown_r, hcm, 0.45),
                          "VarA": (0.86, 0.9, 0.8, 1), "VarB": (1.1, 1.06, 0.95, 1), "SubsurfaceTint": (0.75, 0.85, 0.35, 1)},
                 textures={"BaseColorTex": load(ROOT + "/Textures/" + cfg["leaves"]), "NormalTex": nrm}, folder=ROOT + "/Trees", clip=0.45)
    for i, s in enumerate(sm.static_materials):
        n = str(s.material_slot_name) + " " + (s.material_interface.get_name() if s.material_interface else "")
        if cfg["slot"] in n:
            sm.set_material(i, mi)
            L("ENV2TR slot %d %s -> %s" % (i, n, mi.get_name()))
    pres = {"voxel": "VOXELIZE", "area": "PRESERVE_AREA", "none": "NONE"}[PRES]
    try:
        set_nanite(sm, True, getattr(unreal.NaniteShapePreservation, pres))
    except Exception as ex:
        L("ENV2TR preserve enum n/a %s" % ex); set_nanite(sm, True)
    save(sm)
    L("ENV2TR %s nanite=%s preserve=%s tris(fallback)=%d" % (dst, sm.get_editor_property("nanite_settings").enabled, pres, sm.get_num_triangles(0)))
L("ENV2TR DONE")
