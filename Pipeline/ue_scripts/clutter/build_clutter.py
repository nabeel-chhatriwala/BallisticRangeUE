# CLUTTER: builds /Game/Maps/Range_Clutter (streamed AlwaysLoaded from Range_Main) = story-driven set dressing + decals:
#   HISM instances of CC0 Poly Haven debris / props (ground-traced against Range_Main, clustered Poisson-disc scatter, random yaw/tilt)
#   + DecalActors (ground: cracked mud, burns, leaves, gravel fans, scuffs, puddles, tyre tracks, paper; walls: rust, stains, dirt, stencils).
# Layers are switchable (CARGS {"layers": [...]} or clutter_cfg.json) so every hill-climb iteration is a reproducible rebuild.
# Optionally captures the benchmark stills in the same process (CARGS "shoot": true, "tag": "_iNN").   run.sh gpu build_clutter.py
import json, math, os, random, sys, time, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/clutter")
import importlib, clutlib
importlib.reload(clutlib)
from clutlib import *

A = args()
CFG = json.load(open(HERE + "/clutter_cfg.json"))
LAYERS = A["layers"] if "layers" in A else CFG["layers"]
K = CFG.get("knobs", {}); K.update(A.get("knobs", {}))
MAP = "/Game/Maps/Range_Clutter"
DUMP = "C:/Users/confido_employee/ue_scripts/range/dump"
DEC = ROOT + "/Decals"
rnd = random.Random(K.get("seed", 20261123))
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
L("CLT layers %s knobs %s" % (LAYERS, K))
for pre in A.get("pre", []):          # e.g. ["import_ph.py"] with CARGS "ids": [...]
    import runpy
    runpy.run_path(HERE + "/" + pre)


# ------------------------------------------------------------------ meshes
def ph(aid, sub=None, all_=False):
    ms = meshes_in("%s/%s" % (PHR, aid))
    if sub:
        ms = [m for m in ms if sub in m.get_name()]
    ms.sort(key=lambda m: m.get_name())
    if not ms:
        L("CLT missing PH mesh %s %s" % (aid, sub)); return [] if all_ else None
    return ms if all_ else ms[0]


def imp_mesh(folder, sub=None):
    for a in eal.list_assets(folder, recursive=True, include_folder=False):
        if "/StaticMeshes/" in a and "colonly" not in a and (sub is None or sub in a.split("/")[-1]):
            o = eal.load_asset(a.split(".")[0])
            if isinstance(o, unreal.StaticMesh):
                return o
    L("CLT missing mesh %s %s" % (folder, sub)); return None


IMP = "/Game/Imported/Range/Models"
DMP = "/Game/Range/Content/Dump/mm_meshes/mm_meshes/StaticMeshes/"
M = {
    "stones": ph("namaqualand_stones_01", all_=True), "rocks": ph("namaqualand_rocks_01", all_=True),
    "sandrocks": ph("sand_rocks_small_01", all_=True), "rock09": ph("rock_09", all_=True),
    "bark": ph("bark_debris_01", all_=True), "branches": ph("dry_branches_medium_01", all_=True),
    "qbranch": ph("dead_quiver_branch_01", all_=True), "stump": ph("tree_stump_01"),
    "crate1": ph("wooden_crate_01"), "milcrate": ph("wooden_military_crate"), "pjerry": ph("plastic_jerrycan"),
    "mjerry": ph("metal_jerrycan"), "gloves": ph("garden_gloves_01", all_=True), "boots": ph("rubber_boots", all_=True),
    "sack": ph("compost_bag_02"), "rim": ph("rusted_wheel_rim_01"), "cleaner": ph("multi_cleaner_5_litre"),
    "oilcan": ph("small_oil_can_01"), "spray": ph("spray_paint_bottles_02", all_=True), "cables": ph("modular_electric_cables", all_=True),
    "crowbar": ph("crowbar_01"), "wcan": ph("watering_can_metal_01"), "tape": ph("medical_tape", all_=True),
    "barrier": ph("concrete_road_barrier"), "pcrate": ph("plastic_crate_03"), "wrench": ph("pipe_wrench"),
    "pipes": [m for m in ph("modular_pipes", all_=True) if any(t in m.get_name() for t in ("100cm", "140cm", "200cm"))], "tin": ph("cleaner_tin_01"), "gasmask": ph("old_gas_mask"),
    "tyre": imp_mesh(IMP + "/props/old_tyre"), "pallet": imp_mesh(IMP + "/structures/pallet", "pallet"),
    "carton": imp_mesh(IMP + "/props/cardboard_box_01"), "trashbag": imp_mesh(IMP + "/props/trashbag"),
    "cement": imp_mesh(IMP + "/props/cement_bag"), "ammobox": imp_mesh(IMP + "/props/ammo_box"),
    "milcrate2": imp_mesh(IMP + "/props/old_military_crate"), "jerry_g": imp_mesh(IMP + "/props/metal_jerrycan_green"),
    "barrel": imp_mesh(IMP + "/props/Barrel_01"), "pcrate2": imp_mesh(IMP + "/props/plastic_crate_02"),
    "wcrate2": imp_mesh(IMP + "/props/wooden_crate_02"), "lath": imp_mesh(IMP + "/structures/lath_bundle"),
    "tsand": imp_mesh(IMP + "/structures/target_sandbag"), "sbstack": imp_mesh(IMP + "/structures/sandbag_stack"),
    "plates": imp_mesh(IMP + "/structures/plate_stack"), "frame60": imp_mesh(IMP + "/structures/paper_frame_060"),
    "ammocan": imp_mesh(IMP + "/structures/ammo_can"), "muffs": imp_mesh(IMP + "/structures/ear_muffs"),
    "tarp_stack": imp_mesh(ROOT + "/Made/clt_tarp_stack"), "tarp_crates": imp_mesh(ROOT + "/Made/clt_tarp_crates"),
    "tarp_ground": imp_mesh(ROOT + "/Made/clt_tarp_ground"),
    "brass": [load(DMP + n) for n in ("MM_048_spent_brass_Case556", "MM_049_spent_brass_Case308", "MM_050_spent_brass_Case9mm")],
    "can": [load("/Game/Range/Content/Env2/PH/can_rusted/can_rusted/StaticMeshes/can_rusted")],
    "bottle": load("/Game/Range/Content/Env2/PH/plastic_bottle_gallon/plastic_bottle_gallon/StaticMeshes/plastic_bottle_gallon"),
}
for k, v in M.items():
    vs = v if isinstance(v, list) else [v]
    L("CLTM %s %s" % (k, [(m.get_name(), "%.0fx%.0fx%.0f" % tuple(bbox(m)[2].to_tuple())) for m in vs if m]))


def pick(key):
    v = M.get(key)
    if isinstance(v, list):
        v = [m for m in v if m]
        return rnd.choice(v) if v else None
    return v


# ------------------------------------------------------------------ ground traces (Range_Main + sublevels)
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
P = json.load(open(DUMP + "/places.json"))
POS = {}
for p in P:
    POS.setdefault(p["file"].split("/")[-1].split(".")[0], []).append(p["xf"])
GROUND_OK = ("Landscape", "Berm", "shed", "target_sandbag", "sandbag", "rubber_mat", "timber_backstop", "sleeper_wall", "pallet")


def ground(gx, gz, top=1.6, allow=GROUND_OK, bottom=-8.0):
    s = g2u(gx, top, gz); e = g2u(gx, bottom, gz)
    hits = unreal.SystemLibrary.line_trace_multi(world, s, e, unreal.TraceTypeQuery.TRACE_TYPE_QUERY1, True, [], unreal.DrawDebugTrace.NONE, True)
    for h in hits or []:
        t = h.to_tuple()
        act = t[9] if len(t) > 9 else None
        lab = act.get_actor_label() if act else ""
        if "shed" in lab and t[4].z > 60.0:
            continue
        if allow is None or any(a in lab for a in allow) or (act and isinstance(act, unreal.LandscapeProxy)):
            return t[4], t[7], lab
    return None


inst = {}       # key -> dict(mesh, xs, cull, shadow)
stats = {}


_wmi = {}
# the range glb pallets / laths read too new and bright -> greyer; black / dark props (tyres, cans, sacks, crates) get a sun-bleached dust
# coat (lighter, desaturated): they otherwise punch pure-black holes into the frame (dark_frac) that no CoD frame has
DEFAULT_TINT = {"pallet": (0.55, 0.5, 0.45), "lath_bundle": (0.6, 0.55, 0.5), "old_tyre": (1.9, 1.8, 1.65), "compost_bag_02": (1.7, 1.65, 1.5),
                "ammo_box": (1.5, 1.45, 1.35), "ammo_can": (1.5, 1.45, 1.35), "trashbag": (1.6, 1.55, 1.45), "old_military_crate_a": (1.3, 1.25, 1.15),
                "wooden_military_crate": (1.3, 1.25, 1.15), "plate_stack": (0.8, 0.78, 0.75),
                "clt_tarp_stack": (1.35, 1.2, 0.85), "clt_tarp_ground": (1.4, 1.25, 0.85), "clt_tarp_crates": (1.15, 1.1, 1.0)}   # sun-faded tarps


def weathered(mesh, f, slot=0):
    """MI_CLT_W_<mesh>_<slot>_<f>: child of the mesh's slot MI with BaseTint scaled by f (rgb) -> dirtier / dustier variant for HISM overrides"""
    key = (mesh.get_name(), slot, tuple(f))
    if key in _wmi:
        return _wmi[key]
    name = "MI_CLT_W_%s%s_%s" % (mesh.get_name().replace("-", "_"), "" if slot == 0 else "_s%d" % slot, "".join("%02d" % int(round(x * 20)) for x in f))
    if eal.does_asset_exist(MIF + "/" + name):
        _wmi[key] = load(MIF + "/" + name); return _wmi[key]
    par = mesh.get_material(slot)
    try:
        bt = MEL.get_material_instance_vector_parameter_value(par, "BaseTint")
        bt = [bt.r, bt.g, bt.b]
    except Exception:
        bt = [1, 1, 1]
    mi = make_mi(name, par.get_path_name().split(".")[0], None, {"BaseTint": [bt[0] * f[0], bt[1] * f[1], bt[2] * f[2], 1]}, None, folder=MIF)
    _wmi[key] = mi
    return mi


def put(mesh, gx, gz, scale=1.0, yaw=None, tilt=8.0, sink=0.0, cull=60.0, shadow=True, top=1.6, allow=GROUND_OK, align=0.7,
        sxyz=None, lift=0.0, pitch=None, roll=None, layer="misc", at=None, tint=None):
    if mesh is None:
        return False
    if at is None:
        g = ground(gx, gz, top, allow)
        if g is None:
            return False
        loc, nrm, lab = g
    else:
        loc, nrm = at, None
    yaw = rnd.uniform(0, 360) if yaw is None else yaw
    r_ = rnd.uniform(-tilt, tilt) if roll is None else roll
    p_ = rnd.uniform(-tilt, tilt) if pitch is None else pitch
    if align > 0.0 and nrm is not None:
        r_ += math.degrees(math.atan2(nrm.y, nrm.z)) * align
        p_ -= math.degrees(math.atan2(nrm.x, nrm.z)) * align
    rot = unreal.Rotator(r_, p_, yaw)
    mn, mx, sz = bbox(mesh)
    sc = sxyz or (scale, scale, scale)
    # lowest point of the ROTATED + scaled bounds (tyres on their side, leaning pallets ...) sits on the ground
    xf0 = unreal.Transform(V(0, 0, 0), rot, V(*sc))
    zs = [xf0.transform_location(V(cx_, cy_, cz_)).z for cx_ in (mn.x, mx.x) for cy_ in (mn.y, mx.y) for cz_ in (mn.z, mx.z)]
    hgt = max(zs) - min(zs)
    loc = V(loc.x, loc.y, loc.z - min(zs) - sink * hgt + lift * 100.0)
    tint = tint or DEFAULT_TINT.get(mesh.get_name())
    key = mesh.get_path_name() + ("|%s" % (tint,) if tint else "")
    d = inst.setdefault(key, {"mesh": mesh, "xs": [], "cull": cull, "shadow": shadow, "layer": layer, "tint": tint})
    d["cull"] = max(d["cull"], cull); d["shadow"] = d["shadow"] or shadow
    d["xs"].append(unreal.Transform(loc, rot, V(*sc)))
    stats[layer] = stats.get(layer, 0) + 1
    return True


def scatter(cx, cz, r, n, fn, min_d=0.0, sx=1.0, sz=1.0, rot=0.0, gauss=True):
    """clustered Poisson-ish scatter: n candidates around (cx, cz) (gaussian sigma r/2 or uniform disc), rejected closer than min_d"""
    pts = []
    c, s = math.cos(rot), math.sin(rot)
    tries = 0
    while len(pts) < n and tries < n * 8:
        tries += 1
        if gauss:
            dx, dz = rnd.gauss(0, r * 0.5), rnd.gauss(0, r * 0.5)
        else:
            a = rnd.uniform(0, 2 * math.pi); rr = r * math.sqrt(rnd.random()); dx, dz = math.cos(a) * rr, math.sin(a) * rr
        dx *= sx; dz *= sz
        x, z = cx + dx * c - dz * s, cz + dx * s + dz * c
        if min_d > 0 and any((x - p[0]) ** 2 + (z - p[1]) ** 2 < min_d * min_d for p in pts):
            continue
        pts.append((x, z))
        fn(x, z)
    return pts


def along(pts, step, fn, jitter=0.0):
    for (ax, az), (bx, bz) in zip(pts[:-1], pts[1:]):
        Ln = math.hypot(bx - ax, bz - az); nx, nz = -(bz - az) / Ln, (bx - ax) / Ln
        k = 0.0
        while k < Ln:
            t = k / Ln; o = rnd.uniform(-jitter, jitter)
            fn(ax + (bx - ax) * t + nx * o, az + (bz - az) * t + nz * o, math.degrees(math.atan2(bx - ax, bz - az)))
            k += step * rnd.uniform(0.6, 1.4)


# ------------------------------------------------------------------ decals
decals = []      # (label, mi, loc, rot, size, sort)
_mis = {}


def dmi(kind, cell, grid, rough=0.8, strength=1.0, tint=(1, 1, 1, 1), nstr=0.0):
    """decal MI, named by its parameters (re-used as-is when it exists: other agents' UE processes keep loaded MIs locked)"""
    strength = round(strength * 10) / 10.0; rough = round(rough * 20) / 20.0; nstr = round(nstr * 10) / 10.0
    tq = tuple(int(round(t * 20)) for t in tint)
    key = (kind, tuple(cell), rough, strength, tq, nstr)
    if key in _mis:
        return _mis[key]
    name = "MI_CLT_D_%s_%d%d_r%02d_s%02d_n%02d_t%s" % (kind, cell[0], cell[1], int(rough * 20), int(strength * 10), int(nstr * 10),
                                                    "".join("%02d" % t for t in tq[:3]))
    path = DEC + "/MI/" + name
    if eal.does_asset_exist(path):
        _mis[key] = load(path); return _mis[key]
    tx = {"ground": "T_CLT_Ground", "wet": "T_CLT_Wet", "wall": "T_CLT_Wall", "stencil": "T_CLT_Stencil", "paper": "T_CLT_Paper",
          "tyre": "T_CLT_Tyre", "dust": "T_CLT_Dust", "splash": "T_CLT_Splash", "holes": "T_W3_Holes"}[kind]
    tex_ = load(DEC + "/" + tx) if kind != "holes" else load("/Game/Range/Hero/Decals/T_W3_Holes")
    ntex = load(DEC + "/T_CLT_Ground_n") if kind == "ground" else (load("/Game/Range/Hero/Decals/T_W3_Holes_n") if kind == "holes" else None)
    t = {"DecalTex": tex_}
    if ntex:
        t["NormalTex"] = ntex
    mi = make_mi(name, ROOT + "/Materials/M_CLT_Decal", {"Roughness": rough, "Strength": strength, "NormalStrength": nstr},
                 {"Cell": [float(cell[0]), float(cell[1]), 0, 0], "Grid": [float(grid[0]), float(grid[1]), 0, 0], "Tint": list(tint)}, t, folder=DEC + "/MI")
    _mis[key] = mi
    return mi


GRIDS = {"ground": (4, 4), "wet": (2, 2), "wall": (4, 2), "stencil": (4, 2), "paper": (2, 2), "tyre": (1, 1), "dust": (1, 1), "splash": (1, 1), "holes": (4, 4)}


def gdecal(kind, idx, gx, gz, w, l=None, yaw=None, rough=0.85, strength=1.0, tint=(1, 1, 1, 1), nstr=0.0, depth=0.1, sort=0, top=1.6,
           allow=GROUND_OK, label="g"):
    # depth = full projection depth (m); keep it thin so the decals do not stain props sitting on the ground
    """ground decal (godot x, z; w x l metres)"""
    g = ground(gx, gz, top, allow)
    if g is None:
        return False
    loc = g[0]
    gr = GRIDS[kind]; cell = (idx % gr[0], (idx // gr[0]) % gr[1])
    mi = dmi(kind, cell, gr, rough, strength, tint, nstr)
    yaw = rnd.uniform(0, 360) if yaw is None else yaw
    l = l or w
    decals.append(("CltDecal_%s_%d" % (label, len(decals)), mi, loc, unreal.Rotator(0, -90, yaw), (depth * 100.0, l * 50.0, w * 50.0), sort))
    stats["decal_" + label] = stats.get("decal_" + label, 0) + 1
    return True


def wdecal(kind, idx, loc, normal_yaw, w, h, roll=0.0, rough=0.8, strength=1.0, tint=(1, 1, 1, 1), nstr=0.0, depth=0.3, sort=1, label="w"):
    """wall decal at UE location; normal_yaw = UE yaw (deg) of the direction the decal projects INTO the surface"""
    gr = GRIDS[kind]; cell = (idx % gr[0], (idx // gr[0]) % gr[1])
    mi = dmi(kind, cell, gr, rough, strength, tint, nstr)
    decals.append(("CltDecal_%s_%d" % (label, len(decals)), mi, loc, unreal.Rotator(roll, 0, normal_yaw), (depth * 100.0, w * 50.0, h * 50.0), sort))
    stats["decal_" + label] = stats.get("decal_" + label, 0) + 1


# ================================================================== LAYERS (godot coords: x right, z toward the shooter; downrange = -z)
BENCHES = [(xf[9], xf[11]) for xf in POS.get("bench", [])]
TG = json.load(open(DUMP + "/targets.json"))
TGT = [(t["xf"][9], t["xf"][11], t.get("id", "")) for t in TG]
FENCE = [(xf[9], xf[11]) for xf in POS.get("modular_chainlink_fence", [])]
DENS = K.get("density", 1.0)


def nn(n):
    return max(0, int(round(n * DENS)))


def lay_firing_line():
    # spent brass: right-handed ejection fans on the slab behind / beside each bench, strays on the gravel apron
    for (bx, bz) in BENCHES:
        for i in range(nn(rnd.randint(90, 160))):
            x = bx + abs(rnd.gauss(0.8, 0.8)); z = bz + rnd.gauss(0.3, 1.0)
            put(pick("brass"), x, z, 1.0, tilt=0.0, roll=0.0, align=0.0, cull=22.0, shadow=False, top=0.8, layer="brass")
        for i in range(nn(rnd.randint(10, 25))):
            put(pick("brass"), bx + rnd.uniform(-1.0, 2.2), bz + rnd.uniform(-3.5, -1.4), 1.0, tilt=0.0, align=0.0, cull=22.0, shadow=False, layer="brass")
        # the shooter's litter: crushed carton boxes, ammo boxes, tape, gloves, a bottle
        if rnd.random() < 0.8:
            put(M["carton"], bx + rnd.uniform(0.6, 1.4), bz + rnd.uniform(0.6, 1.6), 1.0, sxyz=(0.32, 0.25, 0.08), tilt=4, cull=40, top=0.8, layer="fl_litter")
        for k in range(rnd.randint(1, 3)):
            put(M["ammobox"], bx + rnd.uniform(-1.0, 1.5), bz + rnd.uniform(0.6, 2.0), 1.0, tilt=10 if rnd.random() < 0.5 else 85, cull=40, top=0.8, layer="fl_litter")
        if rnd.random() < 0.5:
            put(pick("tape"), bx + rnd.uniform(-0.8, 0.8), bz + rnd.uniform(0.7, 1.8), 1.0, tilt=80, cull=25, top=0.8, layer="fl_litter")
        if rnd.random() < 0.35:
            put(pick("gloves"), bx + rnd.uniform(-1.2, 1.2), bz + rnd.uniform(0.8, 2.0), 1.0, tilt=15, cull=30, top=0.8, layer="fl_litter")
        if rnd.random() < 0.4:
            put(M["bottle"], bx + rnd.uniform(-1.4, 1.4), bz + rnd.uniform(-2.0, 2.0), 0.6, tilt=88, cull=35, top=0.8, layer="fl_litter")
    # forward of the line: blown paper / carton scraps and a few cans on the gravel apron
    for i in range(nn(30)):
        x, z = rnd.uniform(-13.5, 13.5), rnd.uniform(-4.8, -1.6)
        if rnd.random() < 0.5:
            put(pick("can"), x, z, 1.0, tilt=90, sxyz=(1.1, 1.1, 0.4) if rnd.random() < 0.4 else None, cull=35, layer="fl_litter")
        else:
            put(pick("stones"), x, z, rnd.uniform(0.6, 1.4), tilt=30, sink=0.3, cull=40, layer="fl_stones")


def lay_targets():
    for (tx, tz, tid) in TGT:
        if tz < -40:
            continue
        steel = tid.startswith("steel")
        # ricochet chips + splinters fanning out behind / below the target, stone chips in front (lead splash zone)
        scatter(tx, tz - 0.6, 1.8, nn(45), lambda x, z: put(pick("stones"), x, z, rnd.uniform(0.3, 0.9), tilt=35, sink=0.35, cull=45, layer="tgt_chips"),
                min_d=0.08, sz=1.4)
        scatter(tx, tz + 0.2, 1.0, nn(18 if not steel else 8), lambda x, z: put(pick("bark"), x, z, rnd.uniform(0.25, 0.55), tilt=25, cull=35, layer="tgt_splinters"),
                min_d=0.1)
        # broken / retired stand bits: a lath, a sandbag knocked over, a plate leaning on the bag
        put(M["lath"], tx + rnd.uniform(0.8, 1.6), tz + rnd.uniform(-0.6, 0.4), 1.0, tilt=4, pitch=rnd.uniform(-4, 4), sxyz=(1.0, 0.45, 0.6), cull=60, layer="tgt_props")
        put(M["tsand"], tx + rnd.uniform(-1.4, -0.7), tz + rnd.uniform(-0.3, 0.6), 1.0, tilt=12, cull=60, layer="tgt_props")
        if steel and rnd.random() < 0.7:
            put(M["plates"], tx + rnd.uniform(1.0, 1.8), tz + rnd.uniform(-1.4, -0.6), 1.0, tilt=10, cull=60, layer="tgt_props")
        for k in range(rnd.randint(2, 4)):
            put(pick("can"), tx + rnd.uniform(-1.5, 1.5), tz + rnd.uniform(-0.8, 1.2), 1.0, tilt=90, sxyz=(1.1, 1.1, 0.35) if rnd.random() < 0.5 else None, cull=40, layer="tgt_props")
    # timber backstop: retired frames + target backers leaning on it, pallets, shot-up plates, carton heaps
    bx, bz = -4.16, -28.4
    for k in range(3):
        put(M["carton"], bx + rnd.uniform(-2.4, 2.4), bz + rnd.uniform(0.5, 1.6), 1.0, sxyz=(0.6, 0.5, 0.06), tilt=8, cull=60, layer="tgt_props")
    put(M["plates"], bx - 2.6, bz + 1.2, 1.0, tilt=6, cull=60, layer="tgt_props")
    put(M["tarp_ground"], bx + 4.6, bz + 1.4, 1.0, tilt=2, cull=80, layer="tgt_props")
    put(M["tyre"], bx + 3.4, bz + 0.6, 1.0, roll=rnd.uniform(-8, 8), tilt=4, sink=0.15, cull=80, layer="tgt_props")
    scatter(bx, bz + 0.9, 2.2, nn(50), lambda x, z: put(pick("bark"), x, z, rnd.uniform(0.25, 0.6), tilt=25, cull=35, layer="tgt_splinters"), min_d=0.08, sx=1.6)
    scatter(bx, bz + 0.9, 2.5, nn(60), lambda x, z: put(pick("stones"), x, z, rnd.uniform(0.3, 0.9), tilt=35, sink=0.3, cull=45, layer="tgt_chips"), min_d=0.08, sx=1.6)
    # 50 m frames strip (downrange right)
    for (x, z) in ((17.3, -50.2), (19.2, -50.6), (21.0, -51.0)):
        scatter(x, z + 0.4, 1.2, nn(10), lambda x_, z_: put(pick("bark"), x_, z_, rnd.uniform(0.6, 1.2), tilt=20, cull=40, layer="tgt_splinters"), min_d=0.15)


def lay_berms():
    # berm toes: rubble that rolled / was dug down, dead branches, bark, a half-sunk tyre; inner (lane-facing) toes get more
    toes = [((-7.4, -1.0), (-7.4, -31.5), 1.0), ((-13.6, -1.0), (-13.6, -31.5), 0.6), ((-19.4, -1.0), (-19.4, -31.5), 0.5),
            ((-26.5, -29.6), (-6.2, -29.6), 1.0), ((-20.0, -107.0), (2.0, -107.0), 0.8)]
    for (a, b, w) in toes:
        Ln = math.hypot(b[0] - a[0], b[1] - a[1])
        ncl = int(Ln / 2.0 * w * DENS)
        for c in range(ncl):
            t = rnd.random(); cx, cz = a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t
            u = rnd.random()
            if u < 0.55:       # rubble cluster
                scatter(cx, cz, 1.1, rnd.randint(8, 18), lambda x, z: put(pick("rocks"), x, z, rnd.uniform(0.7, 1.6), tilt=35, sink=0.35, cull=80,
                        layer="berm_rubble") if rnd.random() < 0.45 else put(pick("stones"), x, z, rnd.uniform(0.8, 2.0), tilt=35, sink=0.3, cull=60,
                        layer="berm_rubble"), min_d=0.12, sx=2.0)
            elif u < 0.8:      # dead wood
                put(pick("branches"), cx, cz, rnd.uniform(0.7, 1.2), tilt=10, cull=70, layer="berm_wood")
                scatter(cx, cz, 0.6, rnd.randint(3, 7), lambda x, z: put(pick("bark"), x, z, rnd.uniform(0.7, 1.3), tilt=20, cull=45, layer="berm_wood"), min_d=0.1)
            elif u < 0.9:
                put(pick("qbranch"), cx, cz, rnd.uniform(0.6, 1.0), tilt=10, cull=70, layer="berm_wood")
            else:
                put(M["tyre"], cx, cz, 1.0, pitch=rnd.uniform(-35, 35), roll=rnd.uniform(-35, 35), tilt=0, sink=0.35, cull=80, layer="berm_props")


def lay_fence():
    # windblown litter caught at the fence foot, dead branches, a rim, cans; clustered at the corners / posts
    for i, (x, z) in enumerate(FENCE):
        if rnd.random() > 0.35 * DENS:
            continue
        u = rnd.random()
        if u < 0.3:
            put(M["trashbag"], x + rnd.uniform(-0.3, 0.3), z + rnd.uniform(-0.3, 0.3), rnd.uniform(0.5, 0.8), tilt=15, sink=0.1, cull=70, layer="fence")
        elif u < 0.55:
            put(pick("branches"), x, z, rnd.uniform(0.6, 1.0), tilt=10, cull=60, layer="fence")
        elif u < 0.75:
            for k in range(rnd.randint(1, 3)):
                put(pick("can") if rnd.random() < 0.6 else M["bottle"], x + rnd.uniform(-0.6, 0.6), z + rnd.uniform(-0.6, 0.6), 1.0 if rnd.random() < 0.6 else 0.6,
                    tilt=90, cull=40, layer="fence")
        elif u < 0.85:
            put(M["rim"], x + rnd.uniform(-0.4, 0.4), z + rnd.uniform(-0.4, 0.4), 1.0, pitch=rnd.uniform(-80, -60), tilt=5, cull=60, layer="fence")
        else:
            scatter(x, z, 0.5, rnd.randint(3, 6), lambda x_, z_: put(pick("stones"), x_, z_, rnd.uniform(0.5, 1.2), tilt=30, sink=0.3, cull=45, layer="fence"))


def lay_yard():
    # container yard behind the shed (x 15-27, z 6-15): stacks, tyres, spills, cables, pipes, jerrycans; downrange container (31.5, -63)
    def pallet_stack(x, z, n, yaw):
        for k in range(n):
            put(M["pallet"], x + rnd.uniform(-0.04, 0.04), z + rnd.uniform(-0.04, 0.04), 1.0, yaw=yaw + rnd.uniform(-6, 6), tilt=1.5, align=0,
                lift=0.144 * k, cull=120, layer="yard")

    def tyre_stack(x, z, n):
        for k in range(n):
            put(M["tyre"], x + rnd.uniform(-0.05, 0.05), z + rnd.uniform(-0.05, 0.05), 1.0, roll=90 + rnd.uniform(-3, 3), pitch=rnd.uniform(-3, 3), tilt=0,
                align=0, lift=0.18 * k, cull=100, layer="yard")
    pallet_stack(25.8, 9.0, 5, 12); pallet_stack(26.0, 10.4, 3, 8)
    put(M["tarp_stack"], 25.8, 9.0, 1.0, yaw=12 + 90, tilt=1, align=0, lift=0.0, cull=120, layer="yard")
    put(M["pallet"], 27.3, 11.0, 1.0, yaw=100, roll=-70, tilt=0, align=0, cull=100, layer="yard")
    tyre_stack(24.6, 7.2, 4); tyre_stack(23.8, 6.8, 2)
    put(M["tyre"], 23.2, 7.9, 1.0, pitch=rnd.uniform(-20, 20), tilt=8, cull=80, layer="yard")
    put(M["rim"], 22.2, 7.0, 1.0, pitch=-75, tilt=5, cull=60, layer="yard")
    put(M["milcrate"], 18.0, 14.6, 1.0, yaw=8, tilt=1.5, cull=80, layer="yard")
    put(M["milcrate"], 18.1, 14.6, 1.0, yaw=-4, tilt=1.5, lift=0.45, cull=80, layer="yard", align=0)
    put(M["crate1"], 16.9, 14.4, 1.0, yaw=30, tilt=2, cull=80, layer="yard")
    for k in range(3):
        put(pick("pjerry") if k else M["mjerry"], 19.8 + k * 0.45, 14.4 + rnd.uniform(-0.1, 0.1), 1.0, yaw=rnd.uniform(-20, 20), tilt=2, cull=60, layer="yard")
    put(M["mjerry"], 20.4, 13.6, 1.0, roll=88, tilt=3, cull=60, layer="yard")
    for k in range(4):
        put(pick("pipes"), 15.6 + rnd.uniform(-0.3, 0.3), 7.0 + k * 0.18, 1.0, yaw=rnd.uniform(80, 100), roll=90, tilt=2, cull=70, layer="yard")
    put(M["cleaner"], 19.6, 10.6, 1.0, tilt=3, cull=40, layer="yard"); put(M["oilcan"], 18.9, 9.9, 1.0, roll=85, tilt=3, cull=30, layer="yard")
    put(M["tin"], 21.8, 10.2, 1.0, tilt=3, cull=30, layer="yard"); put(M["wrench"], 17.9, 9.0, 1.0, tilt=3, roll=90, cull=30, layer="yard")
    put(M["crowbar"], 16.6, 9.9, 1.0, roll=90, tilt=3, cull=30, layer="yard")
    put(M["barrier"], 27.6, 14.0, 1.0, yaw=95, tilt=1, cull=120, layer="yard"); put(M["barrier"], 27.7, 6.4, 1.0, yaw=80, tilt=1, cull=120, layer="yard")
    scatter(21.0, 10.5, 4.0, nn(40), lambda x, z: put(pick("stones"), x, z, rnd.uniform(0.6, 1.5), tilt=30, sink=0.3, cull=45, layer="yard"), min_d=0.2, sx=1.5)
    scatter(21.0, 10.5, 4.0, nn(10), lambda x, z: put(pick("can") if rnd.random() < 0.7 else M["bottle"], x, z, 1.0 if rnd.random() < 0.7 else 0.6, tilt=90, cull=35, layer="yard"),
            min_d=0.5, sx=1.5)
    # downrange container: spill of crates, pallets, a tyre, drums
    cx, cz = 31.5, -63.0
    put(M["pallet"], cx - 2.2, cz + 2.2, 1.0, yaw=40, tilt=3, cull=150, layer="yard")
    put(M["pallet"], cx - 2.3, cz + 2.2, 1.0, yaw=55, tilt=3, lift=0.144, align=0, cull=150, layer="yard")
    put(M["tyre"], cx - 1.6, cz - 1.8, 1.0, roll=90, tilt=3, cull=120, layer="yard")
    put(M["tyre"], cx - 1.0, cz - 2.3, 1.0, roll=rnd.uniform(-15, 15), tilt=6, cull=120, layer="yard")
    put(M["milcrate2"], cx + 2.6, cz + 2.0, 1.0, yaw=20, tilt=2, cull=120, layer="yard")
    put(M["tarp_crates"], cx + 3.6, cz + 0.4, 1.0, yaw=75, tilt=1, cull=150, layer="yard")
    put(M["sack"], cx + 1.8, cz + 2.5, 1.0, tilt=8, cull=80, layer="yard"); put(M["sack"], cx + 2.2, cz + 2.9, 1.0, tilt=8, cull=80, layer="yard")
    scatter(cx, cz + 2.0, 3.0, nn(25), lambda x, z: put(pick("stones"), x, z, rnd.uniform(0.6, 1.4), tilt=30, sink=0.3, cull=60, layer="yard"), min_d=0.2, sx=1.8)


def lay_shed():
    # shed rear walkway (z ~ 7.5-9) and side ends: pallets leaning on the wall, boots, watering can, hose/cables, sacks, litter
    put(M["pallet"], -6.8, 8.35, 1.0, yaw=0, roll=-75, tilt=0, align=0, cull=80, layer="shed")
    put(M["pallet"], -6.0, 8.40, 1.0, yaw=4, roll=-78, tilt=0, align=0, cull=80, layer="shed")
    put(M["pallet"], 9.0, 8.35, 1.0, yaw=-2, roll=-74, tilt=0, align=0, cull=80, layer="shed")
    put(pick("boots"), -3.6, 8.3, 1.0, tilt=3, cull=30, layer="shed")
    put(M["wcan"], 1.4, 8.4, 1.0, tilt=3, cull=40, layer="shed")
    put(pick("pipes"), -1.0, 8.6, 1.0, yaw=88, roll=90, tilt=2, cull=40, layer="shed")
    put(M["sack"], 6.4, 8.4, 1.0, tilt=10, cull=60, layer="shed"); put(M["sack"], 6.9, 8.6, 1.0, tilt=10, cull=60, layer="shed")
    put(M["cement"], 7.4, 8.4, 1.0, tilt=6, cull=60, layer="shed")
    put(M["pcrate"], 12.6, 8.5, 1.0, yaw=10, tilt=2, cull=60, layer="shed")
    put(M["pcrate"], 12.6, 8.5, 1.0, yaw=-5, tilt=2, lift=0.3, align=0, cull=60, layer="shed")
    for side in (-15.6, 15.6):
        put(M["trashbag"], side, rnd.uniform(1, 6), 0.7, tilt=12, cull=60, layer="shed")
        put(M["carton"], side + (0.4 if side > 0 else -0.4), rnd.uniform(1, 6), 0.6, tilt=12, cull=60, layer="shed")
    for i in range(nn(24)):
        x, z = rnd.uniform(-14.5, 14.5), rnd.uniform(8.2, 9.6)
        u = rnd.random()
        if u < 0.4:
            put(pick("can"), x, z, 1.0, tilt=90, cull=35, layer="shed")
        elif u < 0.6:
            put(M["bottle"], x, z, 0.6, tilt=88, cull=35, layer="shed")
        else:
            put(pick("stones"), x, z, rnd.uniform(0.5, 1.2), tilt=30, sink=0.3, cull=40, layer="shed")


def lay_hip():
    # foreground framing in the player's hip view at bench 4 (x 0, z 0; camera ~ (0.15, 1.45, 1.0) looking down-range): the bench top
    # and its sides are in frame, the ground in front from ~1.5 m. Sandbags / ammo can / range bag at the bench sides, kit on the bench top,
    # brass + a dropped carton on the gravel in front.
    bx, bz = 0.0, 0.0
    put(M["sbstack"], bx - 1.15, bz - 0.2, 0.9, yaw=92, tilt=2, cull=60, top=0.6, layer="hip")
    put(M["tsand"], bx + 1.05, bz - 0.45, 1.0, yaw=10, tilt=6, cull=50, top=0.6, layer="hip")
    put(M["tsand"], bx + 1.2, bz - 0.3, 1.0, yaw=-20, tilt=8, lift=0.1, cull=50, top=0.6, layer="hip", align=0)
    put(M["ammocan"], bx - 0.95, bz - 0.75, 1.0, yaw=25, tilt=2, cull=40, top=0.6, layer="hip")
    put(M["sack"], bx + 1.05, bz + 0.25, 0.85, yaw=70, tilt=6, cull=40, top=0.6, layer="hip")
    put(M["ammobox"], bx + 0.85, bz - 0.9, 1.0, yaw=-15, roll=88, tilt=0, cull=30, top=0.6, layer="hip")
    # bench top (~0.9 m): tape, gloves, a carton, loose brass, a second ammo box
    for (x, z, key, kw) in ((0.3, -0.3, "tape", {"roll": 90}), (-0.32, -0.25, "gloves", {}), (0.38, 0.05, "carton", {"sxyz": (0.22, 0.16, 0.1)}),
                            ):
        put(pick(key), bx + x, bz + z, 1.0, tilt=6, cull=25, top=1.3, allow=("bench",), layer="hip", **kw)
    for i in range(nn(25)):
        put(pick("brass"), bx + rnd.uniform(-0.45, 0.45), bz + rnd.uniform(-0.45, 0.2), 1.0, tilt=0, align=0, cull=15, shadow=False, top=1.3,
            allow=("bench",), layer="hip")
    for i in range(nn(30)):
        put(pick("brass"), bx + rnd.uniform(-1.6, 2.0), bz + rnd.uniform(-3.2, -1.3), 1.0, tilt=0, align=0, cull=20, shadow=False, layer="hip")
    put(M["carton"], bx - 0.9, bz - 2.1, 1.0, sxyz=(0.3, 0.24, 0.07), tilt=6, cull=40, layer="hip")
    put(pick("can"), bx + 1.4, bz - 2.4, 1.0, tilt=90, sxyz=(1.1, 1.1, 0.4), cull=30, layer="hip")


# ------------------------------------------------------------------ decal layers
def lay_ground_decals():
    # cracked dry mud + dirt scuffs on the gravel apron & lanes, burn patches near the 25 m line, leaf litter under trees / at fence, moss in shade
    # (i04: dirt/cracked decals over the gravel apron smeared the gravel detail -> only a few small oil / wet stains there now)
    for i in range(nn(8)):
        gdecal("wet", rnd.randrange(4), rnd.uniform(-13, 13), rnd.uniform(-4.6, -1.8), rnd.uniform(0.3, 0.7), rough=0.4, strength=0.45, label="apron", sort=1)
    for (tx, tz, tid) in TGT:
        if tz < -40:
            continue
        gdecal("ground", 14, tx, tz - 0.4, 1.6, yaw=None, rough=0.85, strength=0.8, nstr=0.8, label="tgt")
        gdecal("paper", rnd.randrange(3), tx + rnd.uniform(-1.2, 1.2), tz + rnd.uniform(-0.5, 1.0), rnd.uniform(0.15, 0.3), rough=0.9, strength=1.0, label="paper")
        gdecal("paper", rnd.randrange(4), tx + rnd.uniform(-1.5, 1.5), tz + rnd.uniform(-1.0, 1.5), rnd.uniform(0.15, 0.35), rough=0.9, strength=1.0, label="paper")
    for (x0, x1, z0, z1, n, cells, s0, s1) in ((-9.0, -5.0, -30.0, -2.0, 0, [0, 1, 2, 14], 1.0, 2.0),     # a08 ablation: lane decals hurt
                                               (-27.0, -6.0, -30.5, -28.6, 8, [8, 9], 1.2, 2.0)):
        for i in range(nn(n)):
            gdecal("ground", rnd.choice(cells), rnd.uniform(x0, x1), rnd.uniform(z0, z1), rnd.uniform(s0, s1), rough=0.9, strength=0.6, nstr=0.8, label="lanes")
    for (x, z) in ():          # a08 ablation: burn patches hurt
        gdecal("ground", rnd.choice([3, 4]), x, z, rnd.uniform(1.6, 2.4), rough=0.95, strength=0.9, nstr=0.5, label="burn")
    # gravel spill fans off the slab apron onto the lawn edge, and off the yard pad
    for i in range(nn(16)):
        x = rnd.uniform(-13.5, 13.5)
        gdecal("ground", rnd.choice([8, 9]), x, -4.9, rnd.uniform(1.0, 1.8), rnd.uniform(1.2, 2.0), yaw=rnd.uniform(-20, 20), rough=0.85, strength=0.9, nstr=0.7, label="fan")
    # leaf litter + withered grass along the fence and shed rear, moss in the shade at the shed back
    for (x, z) in FENCE[::3]:
        gdecal("ground", rnd.choice([5, 6, 7, 12]), x + rnd.uniform(-0.6, 0.6), z + rnd.uniform(-0.6, 0.6), rnd.uniform(1.0, 2.2), rough=0.85, strength=0.85, nstr=0.6, label="leaves")
    for i in range(nn(12)):
        gdecal("ground", rnd.choice([5, 6, 7, 13, 12]), rnd.uniform(-14.5, 14.5), rnd.uniform(8.3, 9.6), rnd.uniform(0.9, 1.8), rough=0.85, strength=0.85, nstr=0.6, label="shedrear")
    # dust drifts against the bench legs / sandbags / berm toes (cell 15: dense edge at the top = the object side)
    for (bx, bz) in BENCHES:
        gdecal("dust", 0, bx, bz - 0.45, 1.4, 0.9, yaw=rnd.uniform(-10, 10), rough=0.95, strength=0.55, label="dust")
    # yard: oil + wet patches, tyre tracks along the gate -> yard track
    for i in range(nn(8)):
        gdecal("ground", rnd.choice([15, 0, 1, 2]), rnd.uniform(16, 27), rnd.uniform(6, 15), rnd.uniform(1.2, 2.4), rough=0.9, strength=0.7, nstr=0.6, label="yard")


def lay_paper():
    # torn target paper / pasters / carton scraps: blown from the target lines and dropped at the firing line (bright, small, many)
    for (tx, tz, tid) in TGT:
        if tz < -40:
            continue
        scatter(tx, tz + 0.5, 2.0, nn(10), lambda x, z: gdecal("paper", rnd.randrange(4), x, z, rnd.uniform(0.12, 0.3), rough=0.9, strength=1.0,
                                                                label="paper", sort=3), min_d=0.15, sx=1.5)
    scatter(-4.16, -27.6, 3.0, nn(22), lambda x, z: gdecal("paper", rnd.randrange(4), x, z, rnd.uniform(0.12, 0.35), rough=0.9, strength=1.0,
                                                              label="paper", sort=3), min_d=0.2, sx=1.6)
    for (bx, bz) in BENCHES:
        scatter(bx + 0.3, bz - 2.4, 1.6, nn(6), lambda x, z: gdecal("paper", rnd.randrange(4), x, z, rnd.uniform(0.1, 0.25), rough=0.9, strength=1.0,
                                                                   label="paper", sort=3), min_d=0.3, sx=2.0)
    for (x, z) in FENCE[::2]:      # caught in the chain-link foot
        if rnd.random() < 0.5:
            gdecal("paper", rnd.randrange(4), x + rnd.uniform(-0.3, 0.3), z + rnd.uniform(-0.3, 0.3), rnd.uniform(0.15, 0.35), rough=0.9, label="paper", sort=3)


def lay_bench():
    # every bench top: oil / solvent stains, a tape / paper scrap, loose brass, an empty carton -- the player's bench (x 0) keeps its centre clear
    for (bx, bz) in BENCHES:
        g = None
        for (ox, oz) in ((0.07, 0.1), (0.2, -0.2), (-0.2, 0.25), (0.33, 0.0)):     # avoid the gaps between the boards
            g = g or ground(bx + ox, bz + oz, 1.4, ("bench",))
        if g is None:
            L("CLT bench top not found at %.1f %.1f" % (bx, bz)); continue
        for k in range(rnd.randint(2, 4)):
            x = bx + rnd.choice([-1, 1]) * rnd.uniform(0.15, 0.42); z = bz + rnd.uniform(-0.4, 0.5)
            gdecal("wet", rnd.randrange(4), x, z, rnd.uniform(0.1, 0.22), rough=0.35, strength=rnd.uniform(0.2, 0.35), top=1.4, allow=("bench",),
                   label="benchstain", sort=2, depth=0.06)
        for k in range(rnd.randint(1, 2)):
            gdecal("paper", rnd.randrange(4), bx + rnd.uniform(-0.45, 0.45), bz + rnd.uniform(-0.45, 0.55), rnd.uniform(0.08, 0.16), rough=0.9,
                   top=1.4, allow=("bench",), label="benchpaper", sort=3, depth=0.06)
        for i in range(nn(rnd.randint(6, 16))):
            x = bx + rnd.uniform(-0.48, 0.48)
            if abs(bx) < 0.1 and abs(x) < 0.22:
                continue
            put(pick("brass"), x, bz + rnd.uniform(-0.45, 0.6), 1.0, tilt=0, align=0, cull=15, shadow=False, top=1.4, allow=("bench",), layer="bench")
        if abs(bx) > 0.1 and rnd.random() < 0.6:
            put(M["carton"], bx + rnd.uniform(-0.35, 0.35), bz + rnd.uniform(-0.2, 0.5), 1.0, sxyz=(0.22, 0.16, 0.1), tilt=6, cull=30, top=1.4,
                allow=("bench",), layer="bench")


def lay_posts():
    # shed front posts (x = +-1.5, +-7.5, +-14.5; z = -1.2): kit piled against the post feet on the slab edge -> near-field framing
    # on both sides of the player's lane (posts +-1.5 frame the hip view)
    for px in (-14.5, -7.5, -1.5, 1.5, 7.5, 14.5):
        side = -1 if px < 0 else 1
        kit = rnd.choice(["bags", "crates", "bottles"]) if abs(px) > 2 else "cartons"
        if kit == "cartons":       # the player's lane posts: light carton stack (i07: a dark sandbag stack there read as a black blob)
            put(M["carton"], px + side * 0.45, -0.9, 0.7, yaw=rnd.uniform(-10, 10), tilt=1, cull=40, top=0.6, layer="posts")
            put(M["carton"], px + side * 0.45, -0.9, 0.6, yaw=rnd.uniform(0, 30), tilt=1, lift=0.245, align=0, cull=40, top=0.6, layer="posts")
            put(M["bottle"], px - side * 0.05, -0.75, 0.6, tilt=3, cull=30, top=0.6, layer="posts")
            continue
        x0, z0 = px + side * 0.35, -0.95
        if kit == "bags":
            put(M["sbstack"], x0 + side * 0.1, z0, 0.9, yaw=90 + rnd.uniform(-8, 8), tilt=2, cull=60, top=0.6, layer="posts")
            put(M["tsand"], x0 - side * 0.35, z0 + 0.15, 1.0, yaw=rnd.uniform(0, 360), tilt=8, cull=40, top=0.6, layer="posts")
        elif kit == "crates":
            put(M["milcrate2"], x0 + side * 0.15, z0 + 0.05, 0.8, yaw=rnd.uniform(-10, 10), tilt=1, cull=60, top=0.6, layer="posts")
            put(M["ammocan"], x0 + side * 0.15, z0 + 0.05, 1.0, yaw=rnd.uniform(-20, 20), tilt=1, lift=0.21, align=0, cull=40, top=0.6, layer="posts")
            put(M["carton"], x0 - side * 0.4, z0 + 0.1, 0.55, yaw=rnd.uniform(0, 360), tilt=3, cull=40, top=0.6, layer="posts")
        else:
            for k in range(rnd.randint(2, 4)):
                put(M["bottle"], x0 + rnd.uniform(-0.25, 0.25), z0 + rnd.uniform(-0.1, 0.2), 0.6, tilt=88 if rnd.random() < 0.3 else 3, cull=35, top=0.6,
                    layer="posts")
            put(M["trashbag"], x0 + side * 0.25, z0 + 0.25, 0.6, tilt=10, cull=50, top=0.6, layer="posts")


def lay_wear2():
    # roof drip lines: rain off the front / rear eaves washes the gravel into a line of small fans + darker damp strip;
    # jersey barriers (x -16.4, z -3.4 / -6.5, long side along z, face +x toward the lanes): stencil + chipped paint + base grime
    for zl, yaw0 in ((-1.75, 0.0), (7.75, 180.0)):
        x = -14.8
        while x < 14.8:
            gdecal("ground", rnd.choice([8, 9]), x, zl, rnd.uniform(0.7, 1.1), rnd.uniform(0.9, 1.3), yaw=yaw0 + 90 + rnd.uniform(-15, 15), rough=0.8,
                   strength=0.65, nstr=0.8, label="drip")
            x += rnd.uniform(0.6, 1.1)
        gdecal("wet", 1, 0.0, zl - 0.05 * (1 if yaw0 == 0 else -1), 0.35, 30.0, yaw=0.0, rough=0.5, strength=0.3, label="dripwet", sort=1)
    for (bxz, k) in (((-16.4, -3.4), 0), ((-16.4, -6.5), 1)):
        loc = g2u(bxz[0] + 0.32, 0.5, bxz[1])
        wdecal("stencil", [4, 6][k], loc, -90.0, 0.8, 0.4, rough=0.6, strength=0.75, tint=(0.95, 0.85, 0.15, 1), label="jstencil", depth=0.3)
        wdecal("wall", rnd.choice([6, 7]), g2u(bxz[0] + 0.32, 0.5, bxz[1] + rnd.uniform(-0.8, 0.8)), -90.0, 1.2, 0.7, rough=0.7, strength=0.8, label="jchips", depth=0.3)
        wdecal("wall", rnd.choice([4, 5]), g2u(bxz[0] + 0.32, 0.2, bxz[1]), -90.0, 2.8, 0.45, rough=0.9, strength=0.7, label="jbase", depth=0.3)


def lay_bay():
    # pistol bay floor (x -9 .. -2, z -2 .. -27): drills are shot from the 3 / 5 / 10 m marks -> brass fans there, kicked stones all over
    # (clustered), torn pasters; the bay is walked constantly, so nothing big lies around
    for zm in (-3.0, -5.0, -10.0, -15.0):
        for c in range(rnd.randint(2, 3)):
            cx, cz = rnd.uniform(-7.5, -3.0), zm + rnd.uniform(-0.6, 0.6)
            scatter(cx + 0.6, cz, 0.9, nn(rnd.randint(15, 35)), lambda x, z: put(pick("brass"), x, z, 1.0, tilt=0, align=0, cull=25, shadow=False,
                                                                                 layer="bay_brass"), sx=1.6)
    for c in range(nn(45)):
        cx, cz = rnd.uniform(-8.8, -2.2), rnd.uniform(-27.0, -2.0)
        scatter(cx, cz, 0.7, rnd.randint(3, 9), lambda x, z: put(pick("stones"), x, z, rnd.uniform(0.5, 1.5), tilt=35, sink=0.3, cull=50,
                                                                 layer="bay_stones"), min_d=0.1)
    for c in range(nn(18)):
        gdecal("paper", rnd.randrange(4), rnd.uniform(-8.8, -2.2), rnd.uniform(-26.0, -2.0), rnd.uniform(0.1, 0.25), rough=0.9, label="paper", sort=3)


def lay_wet():
    # puddles: low spots on the track / yard / apron edge (ruts), and wet stains under the jerrycans and drums
    spots = [(16.5, 11.2, 1.6), (13.8, 13.0, 1.2), (9.0, 15.0, 1.3), (-2.0, 16.2, 1.5), (-12.0, 18.2, 1.1), (22.8, 8.8, 1.0),
             (-30.6, 10.0, 1.6), (-31.3, -6.0, 1.4), (-30.8, -30.0, 1.8), (-5.5, -3.9, 0.9), (4.0, -4.3, 0.8)]
    for (x, z, s) in spots:
        gdecal("wet", rnd.randrange(4), x, z, s, s * rnd.uniform(0.6, 1.0), rough=0.06, strength=0.92, label="puddle", sort=2)
        gdecal("ground", rnd.choice([0, 1, 2]), x + rnd.uniform(-0.3, 0.3), z + rnd.uniform(-0.3, 0.3), s * 1.8, rough=0.75, strength=0.6, nstr=0.8, label="puddlerim", sort=1)


def lay_tracks():
    track = [(-15.5, 19.2), (-9.0, 17.6), (0.0, 16.2), (8.0, 15.0), (13.5, 13.4), (16.0, 11.6)]
    along(track, 5.5, lambda x, z, yaw: gdecal("tyre", 0, x, z, 2.0, 6.0, yaw=-yaw + 90 + rnd.uniform(-4, 4), rough=0.9, strength=0.75, label="tyre"))
    along([(-31.0, 30.0), (-31.0, -40.0)], 5.5, lambda x, z, yaw: gdecal("tyre", 0, x + rnd.uniform(-0.3, 0.3), z, 2.0, 6.0, yaw=-yaw + 90 + rnd.uniform(-3, 3),
                                                                         rough=0.9, strength=0.6, label="tyre"))
    # gravel spill / stones along the track edges
    along(track, 1.2, lambda x, z, yaw: put(pick("stones"), x, z, rnd.uniform(0.6, 1.4), tilt=30, sink=0.3, cull=50, layer="track"), jitter=1.4)


def lay_wall_decals():
    """structure wear: rust streaks + chipped paint on the yard & downrange containers, dirt gradients + water stains at the shed rear wall,
    stencils on the backstop / sleeper walls / barriers, bullet pits on the sleeper walls"""
    # shed rear wall (godot z ~ 7.9, facing +z): UE wall normal = -X? godot +z -> UE -X; decal projects INTO the wall = +X -> yaw 0
    for i in range(nn(14)):
        x = rnd.uniform(-14.5, 14.5)
        wdecal("wall", rnd.choice([4, 5]), g2u(x, 0.45, 8.0), 0.0, rnd.uniform(2.0, 3.5), 0.9, rough=0.9, strength=0.85, label="shedbase")
    for i in range(nn(8)):
        x = rnd.uniform(-14.5, 14.5)
        wdecal("wall", rnd.choice([2, 3]), g2u(x, 2.2, 8.0), 0.0, rnd.uniform(1.0, 2.0), 1.6, rough=0.85, strength=0.8, label="shedstain")
    # yard container (centre 23.6, 13.6; long side faces -z toward the yard at z ~ 12.3): rust run + chips
    for i in range(nn(7)):
        x = rnd.uniform(21.0, 26.2)
        wdecal("wall", rnd.choice([0, 1]), g2u(x, 1.7, 12.25), 180.0, rnd.uniform(0.8, 1.5), rnd.uniform(1.2, 2.2), rough=0.85, strength=0.7,
               tint=(0.7, 0.55, 0.45, 1), label="rust", depth=0.25)
        wdecal("wall", rnd.choice([6, 7]), g2u(x + rnd.uniform(-0.5, 0.5), rnd.uniform(0.6, 2.0), 12.25), 180.0, 0.8, 0.8, rough=0.7, strength=0.9, label="chips", depth=0.25)
        wdecal("wall", rnd.choice([4, 5]), g2u(x, 0.35, 12.25), 180.0, 1.6, 0.7, rough=0.9, strength=0.8, label="contbase", depth=0.25)
    # stencils: lane / distance markings sprayed on the timber backstop and the sleeper walls
    wdecal("stencil", 4, g2u(-4.6, 2.05, -28.1), 8.0, 0.55, 0.55, rough=0.6, strength=0.85, tint=(0.95, 0.85, 0.15, 1), label="stencil", depth=0.4)
    wdecal("stencil", 6, g2u(-3.2, 0.35, -28.0), 8.0, 0.9, 0.45, rough=0.6, strength=0.8, tint=(0.85, 0.12, 0.08, 1), label="stencil", depth=0.4)
    for k, x in enumerate((-6.6, -4.0, -1.4, 1.3)):
        wdecal("stencil", [4, 5, 2, 3][k], g2u(x, 0.55, -107.2), 0.0, 0.9, 0.9, rough=0.6, strength=0.8, tint=(0.9, 0.9, 0.85, 1), label="stencil", depth=0.6)
    # bullet pits in the far sleeper wall + backstop flyers
    for i in range(nn(30)):
        x = rnd.uniform(-7.5, 2.4); y = rnd.uniform(0.2, 1.2); s = rnd.uniform(0.04, 0.07)
        wdecal("holes", rnd.randrange(16), g2u(x, y, -107.2), 0.0, s, s, roll=rnd.uniform(0, 360), rough=0.85, strength=1.0, nstr=1.0, label="pits", depth=0.6)


def lay_paths():
    # desire paths: people walk out from the firing line to hang / patch targets -> trampled soil strips through the lawn / gravel,
    # with boot scuffs, a few dropped staples-boxes / target pasters, and gravel kicked off the apron
    routes = [[(-1.5, -1.8), (-2.4, -4.5), (-3.0, -6.4)], [(-2.4, -4.5), (-3.6, -9.5), (-4.4, -14.3)], [(-3.6, -9.5), (-4.8, -17.0), (-5.6, -24.2)],
              [(-4.8, -17.0), (-4.2, -22.0), (-3.8, -24.3)], [(3.0, -2.0), (9.0, -20.0), (15.0, -38.0), (18.5, -49.5)]]
    for pts in routes:
        along(pts, 1.1, lambda x, z, yaw: gdecal("ground", rnd.choice([15, 0, 1, 2, 12]), x, z, rnd.uniform(0.6, 1.0), rnd.uniform(0.9, 1.4),
                                                  yaw=-yaw + rnd.uniform(-25, 25), rough=0.92, strength=0.5, nstr=0.8, label="path"), jitter=0.2)
        along(pts, 3.0, lambda x, z, yaw: put(pick("stones"), x, z, rnd.uniform(0.5, 1.1), tilt=30, sink=0.3, cull=40, layer="path"), jitter=0.5)


def lay_lawn():
    # the long-range lawn is not a golf green: sun-scorched / trampled patches, mole hills of bare soil, leaf drifts under the trees,
    # stones turned up by the mower, a few windblown cans / bottles; clustered (patches of patches), denser near the line
    for c in range(nn(26)):
        cx, cz = rnd.uniform(-1.0, 32.0), -rnd.uniform(4.0, 70.0) ** 1.0
        for k in range(rnd.randint(1, 4)):
            x, z = cx + rnd.gauss(0, 1.8), cz + rnd.gauss(0, 2.5)
            gdecal("ground", rnd.choice([12, 12, 15]), x, z, rnd.uniform(0.9, 2.2), rnd.uniform(1.0, 2.4), rough=0.95, strength=rnd.uniform(0.45, 0.7),
                   nstr=0.5, label="lawn")
        if rnd.random() < 0.5:
            scatter(cx, cz, 1.5, rnd.randint(3, 8), lambda x, z: put(pick("stones"), x, z, rnd.uniform(0.6, 1.6), tilt=30, sink=0.35, cull=60, layer="lawn"),
                    min_d=0.2)
        if rnd.random() < 0.08:
            put(pick("can") if rnd.random() < 0.6 else M["bottle"], cx + rnd.uniform(-1, 1), cz + rnd.uniform(-1, 1), 1.0 if rnd.random() < 0.6 else 0.6,
                tilt=90, cull=50, layer="lawn")
    for c in range(nn(10)):      # mole hills
        x, z = rnd.uniform(0.0, 30.0), -rnd.uniform(6.0, 45.0)
        gdecal("ground", rnd.choice([10, 11]), x, z, rnd.uniform(0.5, 0.8), rough=0.95, strength=1.0, nstr=0.9, label="mole")
        scatter(x, z, 0.25, rnd.randint(4, 7), lambda x_, z_: put(pick("rocks"), x_, z_, rnd.uniform(0.25, 0.5), tilt=40, sink=0.45, cull=45, layer="lawn",
                                                                 sxyz=None), min_d=0.06)


LAYER_FNS = {"bay": lay_bay, "wear2": lay_wear2, "posts": lay_posts, "bench": lay_bench, "paper": lay_paper, "lawn": lay_lawn, "paths": lay_paths, "firing_line": lay_firing_line, "targets": lay_targets, "berms": lay_berms, "fence": lay_fence, "yard": lay_yard, "shed": lay_shed,
             "hip": lay_hip, "ground_decals": lay_ground_decals, "wet": lay_wet, "tracks": lay_tracks, "wall_decals": lay_wall_decals}


def build_decal_material():
    path = ROOT + "/Materials/M_CLT_Decal"
    if eal.does_asset_exist(path) and not A.get("rebuild_mat"):
        return
    import runpy
    runpy.run_path(HERE + "/decal_mat.py")


build_decal_material()
for ln in LAYERS:
    t0 = time.time()
    LAYER_FNS[ln]()
    L("CLT layer %s %.1fs" % (ln, time.time() - t0))
L("CLT stats %s" % json.dumps(stats))

# ------------------------------------------------------------------ write the sublevel
if eal.does_asset_exist(MAP):
    unreal.EditorLoadingAndSavingUtils.load_map(MAP)
    w2 = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    for a_ in unreal.GameplayStatics.get_all_actors_of_class(w2, unreal.Actor):
        lab = a_.get_actor_label()
        if lab.startswith("Clutter_") or lab.startswith("CltDecal_"):
            eas.destroy_actor(a_)
else:
    w2 = unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
sds = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
total = 0; ncomp = 0
for key, d in sorted(inst.items(), key=lambda kv: kv[1]["layer"]):
    a = eas.spawn_actor_from_class(unreal.Actor, V(0, 0, 0))
    a.set_actor_label("Clutter_%s_%s%s" % (d["layer"], d["mesh"].get_name(), "_w" if d.get("tint") else "")); a.set_folder_path("Clutter/" + d["layer"])
    handles = sds.k2_gather_subobject_data_for_instance(a)
    h, fail = sds.add_new_subobject(unreal.AddNewSubobjectParams(parent_handle=handles[0], new_class=unreal.HierarchicalInstancedStaticMeshComponent, blueprint_context=None))
    comp = unreal.SubobjectDataBlueprintFunctionLibrary.get_object(unreal.SubobjectDataBlueprintFunctionLibrary.get_data(h))
    comp.set_static_mesh(d["mesh"])
    if d.get("tint"):
        for si in range(len(d["mesh"].static_materials)):
            comp.set_material(si, weathered(d["mesh"], d["tint"], si))
    comp.set_editor_property("instance_start_cull_distance", int(d["cull"] * 100 * 0.8))
    comp.set_editor_property("instance_end_cull_distance", int(d["cull"] * 100))
    comp.set_editor_property("cast_shadow", d["shadow"])
    comp.set_editor_property("receives_decals", False)
    comp.set_editor_property("mobility", unreal.ComponentMobility.STATIC)
    comp.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
    comp.add_instances(d["xs"], False, True)
    total += len(d["xs"]); ncomp += 1
L("CLT instances %d components %d" % (total, ncomp))
for (label, mi, loc, rot, size, sort) in decals:
    a = eas.spawn_actor_from_class(unreal.DecalActor, loc, rot)
    a.set_actor_label(label); a.set_folder_path("Clutter/Decals")
    dc = a.decal
    dc.set_decal_material(mi)
    dc.set_editor_property("decal_size", V(*size))
    dc.set_editor_property("sort_order", sort)
    dc.set_editor_property("fade_screen_size", 0.004)
L("CLT decals %d (MIs %d)" % (len(decals), len(_mis)))
json.dump({"stats": stats, "instances": total, "components": ncomp, "decals": len(decals), "layers": LAYERS, "knobs": K},
          open(HERE + "/last_build.json", "w"), indent=1)
ok = False
for i in range(40):
    ok = unreal.EditorLoadingAndSavingUtils.save_map(w2, MAP)
    if ok:
        break
    L("CLT save retry %d" % i); time.sleep(20)
L("CLT saved %s ok=%s" % (MAP, ok))
import runpy
runpy.run_path("C:/Users/confido_employee/ue_scripts/range/add_sublevels.py")
if A.get("shoot"):
    runpy.run_path(HERE + "/cap.py")
L("CLT DONE")
