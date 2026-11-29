# WORLD3 targets: (1) M_W3_SteelPlate (port of steel_plate.gdshader + static fresh/painted-over hits) + one MI per steel target
# on the P_Targets_*_PlateMesh actors (meshes untouched: UBRTargetSubsystem binds them by path /proc_Targets/);
# (2) hero stands (blender/world_hero/target_stands.py -> ue_assets_world/glb/w3_target_stands.glb) imported to
# /Game/Range/Hero/Targets and swapped onto the P_Targets_*_StandMesh actors; target number TextRender labels hidden
# (the number is now stencilled geometry on the new boards).  run.sh gpu targets_ue.py   (STEPS env-free: edit STEPS below)
import json, math, os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/world3")
import importlib, w3lib
importlib.reload(w3lib)
from w3lib import *

ARGS = json.load(open(HERE + "/_args.json")) if os.path.exists(HERE + "/_args.json") else {}
STEPS = (ARGS.get("shots") or "mat,import,level").split(",")
LAY = json.load(open("C:/Users/confido_employee/BallisticRange/range/data/layout.json"))["targets"]
TXF = {t["id"]: t for t in json.load(open("C:/Users/confido_employee/ue_scripts/range/dump/targets.json"))}
GLB = "C:/Users/confido_employee/ue_assets_world/glb/w3_target_stands.glb"
DEST = HERO + "/Targets"
M_PLATE = HMAT + "/M_W3_SteelPlate"


def build_plate_material():
    m = new_mat(M_PLATE)
    usage(m)
    code = open(HERE + "/steel_plate.hlsl").read()
    cu = custom(m, code, ["UV", "PS", "Shape", "Seed", "Wear", "NFresh", "NOld"], [("Rough", 1), ("Metal", 1), ("NrmT", 3)], desc="W3 steel plate")
    tc = E(m, unreal.MaterialExpressionTextureCoordinate, -1100, -200)
    MEL.connect_material_expressions(tc, "", cu, "UV")
    ps = vec(m, "PlateSize", (0.45, 0.75, 0, 0), -1100, -100)
    ap = E(m, unreal.MaterialExpressionComponentMask, -900, -100)
    ap.set_editor_property("r", True); ap.set_editor_property("g", True); ap.set_editor_property("b", False); ap.set_editor_property("a", False)
    MEL.connect_material_expressions(ps, "", ap, "")
    MEL.connect_material_expressions(ap, "", cu, "PS")
    y = 0
    for n, v in (("Shape", 1.0), ("Seed", 1.0), ("Wear", 1.0), ("NFresh", 6.0), ("NOld", 10.0)):
        MEL.connect_material_expressions(scalar(m, n, v, -1100, y), "", cu, n); y += 90
    MEL.connect_material_property(cu, "", unreal.MaterialProperty.MP_BASE_COLOR)
    MEL.connect_material_property(cu, "Rough", unreal.MaterialProperty.MP_ROUGHNESS)
    MEL.connect_material_property(cu, "Metal", unreal.MaterialProperty.MP_METALLIC)
    MEL.connect_material_property(cu, "NrmT", unreal.MaterialProperty.MP_NORMAL)
    MEL.recompile_material(m)
    eal.save_loaded_asset(m)
    L("W3TGT plate material built")
    return m


def plate_mis():
    out = {}
    for i, t in enumerate(LAY):
        if t["type"] != "steel":
            continue
        shape = {"gong": 0.0, "ipsc": 1.0, "square": 2.0}[t.get("shape", "square")]
        d = float(t["distance_m"])
        nf = 9 if d <= 30 else (6 if d <= 300 else 4)
        mi = make_mi("MI_W3_Plate_" + t["id"].replace("-", "_"), M_PLATE,
                     {"Shape": shape, "Seed": 1.0 + i * 1.618, "Wear": 1.0, "NFresh": nf, "NOld": 12.0},
                     {"PlateSize": [float(t["width_m"]), float(t["height_m"]), 0, 0]})
        out[t["id"]] = mi
    return out


def import_stands():
    if eal.does_directory_exist(DEST):
        eal.delete_directory(DEST)
    objs = imp(GLB, DEST)
    meshes = {}
    for p in objs:
        a = eal.load_asset(p)
        if isinstance(a, unreal.StaticMesh):
            meshes[a.get_name()] = a
    mis = {}
    for n, sm in meshes.items():
        sm.set_editor_property("nanite_settings", sm.get_editor_property("nanite_settings"))
        src = sm.get_material(0)
        mis[n] = mi_from_gltf(src, "MI_" + n)
        bb = sm.get_bounding_box()
        L("W3TGT mesh %s tris=%d bbox=(%.0f %.0f %.0f)-(%.0f %.0f %.0f) src=%s" % (n, sm.get_num_triangles(0), bb.min.x, bb.min.y, bb.min.z,
                                                                                   bb.max.x, bb.max.y, bb.max.z, src.get_name() if src else None))
        eal.save_loaded_asset(sm)
    return meshes, mis


def level(meshes, mis, pmis):
    unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Structures")
    world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    swaps = load_swaps()
    actors = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor)
    stands = [a for a in actors if a.get_actor_label().endswith("_StandMesh")]
    plates = [a for a in actors if a.get_actor_label().endswith("_PlateMesh")]
    labels = [a for a in actors if isinstance(a, unreal.TextRenderActor)]
    for t in LAY:
        tid = t["id"]
        xf = TXF[tid]["xf"]
        root = unreal.Vector(-xf[11] * 100.0, xf[9] * 100.0, xf[10] * 100.0)
        cen = unreal.Vector(*[c for c in (-TXF[tid]["center"][2] * 100.0, TXF[tid]["center"][0] * 100.0, TXF[tid]["center"][1] * 100.0)])
        # stand: the StandMesh actor whose bounds centre (XY) is nearest the target root
        best, bd = None, 1e18
        for a in stands:
            o, e = a.get_actor_bounds(False)
            d = (o.x - root.x) ** 2 + (o.y - root.y) ** 2
            if d < bd:
                bd, best = d, a
        mname = "W3_Stand_" + tid.replace("-", "_")
        if best is None or mname not in meshes or bd > 400.0 ** 2:
            L("W3TGT WARN no stand for %s (best %s d=%.0f)" % (tid, best.get_actor_label() if best else None, math.sqrt(bd)))
        else:
            c = best.static_mesh_component
            old = pathname(c.static_mesh)
            o0, e0 = best.get_actor_bounds(False)
            record(swaps, best.get_actor_label(), 0, "mesh", old, pathname(meshes[mname]))
            for k in range(c.get_num_materials()):
                record(swaps, best.get_actor_label(), 0, "mat%d" % k, pathname(c.get_material(k)), None)
            c.set_static_mesh(meshes[mname])
            c.set_material(0, mis[mname])
            o1, e1 = best.get_actor_bounds(False)
            L("W3TGT stand %s -> %s  old bounds c=(%.0f,%.0f,%.0f) e=(%.0f,%.0f,%.0f)  new c=(%.0f,%.0f,%.0f) e=(%.0f,%.0f,%.0f)" % (
                best.get_actor_label(), mname, o0.x, o0.y, o0.z, e0.x, e0.y, e0.z, o1.x, o1.y, o1.z, e1.x, e1.y, e1.z))
        # number labels (TextRender) at this target: hidden (stencilled on the new board)
        num = str(int(round(float(t["distance_m"]))))
        for la in labels:
            if la.get_actor_label().split("_")[-1] != num:
                continue
            p = la.get_actor_location()
            if (p.x - root.x) ** 2 + (p.y - root.y) ** 2 < 260.0 ** 2:
                record(swaps, la.get_actor_label(), 0, "hidden", False, True)
                la.set_actor_hidden_in_game(True)
                la.set_is_temporarily_hidden_in_editor(True)
                la.text_render.set_visibility(False)
                la.set_editor_property("hidden", True) if hasattr(la, "hidden") else None
                L("W3TGT hid label %s" % la.get_actor_label())
        # plate material
        if tid in pmis:
            for a in plates:
                o, e = a.get_actor_bounds(False)
                if abs(cen.x - o.x) <= e.x + 3 and abs(cen.y - o.y) <= e.y + 3 and abs(cen.z - o.z) <= e.z + 3:
                    c = a.static_mesh_component
                    record(swaps, a.get_actor_label(), 0, "mat0", pathname(c.get_material(0)), pathname(pmis[tid]))
                    c.set_material(0, pmis[tid])
                    L("W3TGT plate %s -> %s" % (a.get_actor_label(), pmis[tid].get_name()))
    save_swaps(swaps)
    ok = unreal.EditorLoadingAndSavingUtils.save_map(world, "/Game/Maps/Range_Structures")
    L("W3TGT saved Range_Structures ok=%s" % ok)


if "mat" in STEPS:
    build_plate_material()
pmis = plate_mis()
meshes, mis = {}, {}
if "import" in STEPS:
    meshes, mis = import_stands()
else:
    for a in eal.list_assets(DEST, recursive=True, include_folder=False):
        o = eal.load_asset(a.split(".")[0])
        if isinstance(o, unreal.StaticMesh):
            meshes[o.get_name()] = o
            mis[o.get_name()] = eal.load_asset(HMI + "/MI_" + o.get_name())
if "level" in STEPS:
    level(meshes, mis, pmis)
L("W3TGT DONE")
