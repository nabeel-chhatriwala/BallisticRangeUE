# WORLD3 wind flags / socks: M_W3_Flag = two-sided cloth with world-position-offset flutter (port of the Godot flag.gdshader
# wave terms: travelling waves along the cloth growing from the hoist, amplitude / frequency from MPC_BR_Wind WindSpeed, droop at
# low wind) + ripstop weave. The flag meshes (P_WindFlags_*) are static rest-pose sheets; their MIs are swapped to MI_W3_Flag*.
# run.sh gpu flags_ue.py
import json, os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/world3")
import importlib, w3lib
importlib.reload(w3lib)
from w3lib import *

M_FLAG = HMAT + "/M_W3_Flag"
MPC = "/Game/Range/Content/Veg2/MPC_BR_Wind"
WPO = r"""
// UV.x: 0 at the hoist .. 1 at the free end ; N: world normal of the sheet ; L: cloth length (cm, from the object bounds)
float s = saturate(UV.x);
float Lm = max(L * 0.01, 0.3);
float spd = max(Speed, 0.0);
float k = 6.2831 / (Sock > 0.5 ? 1.2 : 0.75);                  // waves per cloth length
float om = 4.0 + spd * 1.6;
float amp = (Sock > 0.5 ? 0.03 : 0.07) * Lm * (0.25 + 0.75 * saturate(spd / 6.0));
float ph = Phase;
float w1 = sin(k * s - om * T + ph + UV.y * 1.3) * amp * s;
float w2 = sin(k * 2.1 * s - om * 1.7 * T + ph * 1.7) * amp * 0.35 * s;
float g = 1.0 + 0.35 * sin(T * 0.7 + ph) * saturate(Gust);
float3 d = N * (w1 + w2) * g;
d.z -= s * s * Lm * 0.08 * (1.0 - saturate(spd / 12.0));       // sag of the free end in light wind
return d * 100.0;
"""


def build():
    m = new_mat(M_FLAG)
    usage(m)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
    tc = E(m, unreal.MaterialExpressionTextureCoordinate, -1400, -300)
    t = E(m, unreal.MaterialExpressionTextureSampleParameter2D, -1100, -300)
    t.set_editor_property("parameter_name", "BaseColorTex")
    t.set_editor_property("texture", unreal.load_asset("/Game/Range/Content/Textures/T_BR_Flag"))
    MEL.connect_material_expressions(tc, "", t, "UVs")
    tint = vec(m, "BaseTint", (1, 1, 1, 1), -1100, -120)
    base = E(m, unreal.MaterialExpressionMultiply, -800, -250)
    MEL.connect_material_expressions(t, "RGB", base, "A"); MEL.connect_material_expressions(tint, "", base, "B")
    MEL.connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
    sss = E(m, unreal.MaterialExpressionMultiply, -600, -100)
    MEL.connect_material_expressions(base, "", sss, "A"); MEL.connect_material_expressions(scalar(m, "Backlight", 0.7, -800, -60), "", sss, "B")
    MEL.connect_material_property(sss, "", unreal.MaterialProperty.MP_SUBSURFACE_COLOR)
    MEL.connect_material_property(scalar(m, "Roughness", 0.68, -600, 20), "", unreal.MaterialProperty.MP_ROUGHNESS)
    MEL.connect_material_property(scalar(m, "Specular", 0.35, -600, 100), "", unreal.MaterialProperty.MP_SPECULAR)
    # WPO
    cu = custom(m, WPO, ["UV", "N", "L", "T", "Speed", "Gust", "Sock", "Phase"], [], x=-500, y=400, desc="W3 flag flutter")
    MEL.connect_material_expressions(tc, "", cu, "UV")
    vn = E(m, unreal.MaterialExpressionVertexNormalWS, -1100, 350)
    MEL.connect_material_expressions(vn, "", cu, "N")
    ob = E(m, unreal.MaterialExpressionObjectBounds, -1300, 450)
    mx = E(m, unreal.MaterialExpressionComponentMask, -1150, 450)
    mx.set_editor_property("r", True); mx.set_editor_property("g", False); mx.set_editor_property("b", False); mx.set_editor_property("a", False)
    my = E(m, unreal.MaterialExpressionComponentMask, -1150, 520)
    my.set_editor_property("r", False); my.set_editor_property("g", True); my.set_editor_property("b", False); my.set_editor_property("a", False)
    MEL.connect_material_expressions(ob, "", mx, ""); MEL.connect_material_expressions(ob, "", my, "")
    mm = E(m, unreal.MaterialExpressionMax, -1000, 480)
    MEL.connect_material_expressions(mx, "", mm, "A"); MEL.connect_material_expressions(my, "", mm, "B")
    MEL.connect_material_expressions(mm, "", cu, "L")
    tm = E(m, unreal.MaterialExpressionTime, -1100, 580)
    MEL.connect_material_expressions(tm, "", cu, "T")
    mpc = unreal.load_asset(MPC)
    names = [str(x.get_editor_property("parameter_name")) for x in mpc.get_editor_property("scalar_parameters")]
    L("W3FLAG MPC scalars %s" % names)
    for i, (pn, inp) in enumerate((("WindSpeed", "Speed"), ("Gust", "Gust"))):
        if pn not in names:
            MEL.connect_material_expressions(scalar(m, "Fallback" + pn, 4.0 if pn == "WindSpeed" else 0.3, -1100, 650 + i * 80), "", cu, inp)
            continue
        p = E(m, unreal.MaterialExpressionCollectionParameter, -1100, 650 + i * 80)
        p.set_editor_property("collection", mpc)
        p.set_editor_property("parameter_name", pn)
        MEL.connect_material_expressions(p, "", cu, inp)
    MEL.connect_material_expressions(scalar(m, "Sock", 0.0, -1100, 830), "", cu, "Sock")
    # per-flag phase from the object position (flags do not move in sync)
    op = E(m, unreal.MaterialExpressionObjectPositionWS, -1300, 900)
    dt = E(m, unreal.MaterialExpressionDotProduct, -1150, 900)
    cv = E(m, unreal.MaterialExpressionConstant3Vector, -1300, 980)
    cv.set_editor_property("constant", unreal.LinearColor(0.0013, 0.0021, 0.0, 0))
    MEL.connect_material_expressions(op, "", dt, "A"); MEL.connect_material_expressions(cv, "", dt, "B")
    MEL.connect_material_expressions(dt, "", cu, "Phase")
    MEL.connect_material_property(cu, "", unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)
    MEL.recompile_material(m)
    eal.save_loaded_asset(m)
    L("W3FLAG material built")


build()
mis = {}
for old, new, sock in (("MI_BR_Flag", "MI_W3_Flag", 0.0), ("MI_BR_FlagRed", "MI_W3_FlagRed", 0.0), ("MI_BR_Sock", "MI_W3_Sock", 1.0)):
    t = unreal.load_asset("/Game/Range/Content/Textures/T_" + old[3:])
    mis["/Game/Range/Content/MI/" + old] = make_mi(new, M_FLAG, {"Sock": sock}, {"BaseTint": [1, 1, 1, 1]}, {"BaseColorTex": t})
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Structures")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
swaps = load_swaps()
n = 0
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.StaticMeshActor):
    c = a.static_mesh_component
    for i in range(c.get_num_materials()):
        m = c.get_material(i)
        p = pathname(m)
        if p in mis:
            record(swaps, a.get_actor_label(), 0, "mat%d" % i, p, pathname(mis[p]))
            c.set_material(i, mis[p])
            n += 1
L("W3FLAG swapped %d flag/sock materials" % n)
save_swaps(swaps)
ok = unreal.EditorLoadingAndSavingUtils.save_map(world, "/Game/Maps/Range_Structures")
L("W3FLAG saved %s" % ok)
