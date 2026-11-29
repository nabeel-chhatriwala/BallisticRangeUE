# ENV2 test: tree_small_02 leaves on Nanite vs non-Nanite, and with a plain masked material (no WPO)
import sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *
src = ROOT + "/Trees/SM_Env2_tree_small_02"
for name, nan in (("SM_T_nonan", False), ("SM_T_nan_plain", True)):
    dst = ROOT + "/Test/" + name
    if eal.does_asset_exist(dst):
        eal.delete_asset(dst)
    sm = eal.duplicate_asset(src, dst)
    if name == "SM_T_nan_plain":
        # plain masked material: Interchange leaves MI reparented? -> simple MI of M_BR_PBR-like masked: use M_BR_Foliage w/o wind
        mi = make_mi("MI_T_leaves_nowind", load(MAT + "/M_BR_Foliage"), scalars={"Flutter": 0.0, "FarAlphaBoost": 0.0},
                     vectors={"WindPrm": (456, 215, 0.0, 0.0)}, textures={"BaseColorTex": load(ROOT + "/Textures/T_tree_small_02_leaves_RGBA")},
                     folder=ROOT + "/Test", clip=0.45)
        sm.set_material(1, mi)
    set_nanite(sm, nan)
    save(sm)
    L("ENV2TT %s nanite=%s" % (dst, nan))
