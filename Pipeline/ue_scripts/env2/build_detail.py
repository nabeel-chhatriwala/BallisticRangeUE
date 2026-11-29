# ENV2: /Game/Maps/Range_Detail = small set dressing (instanced): weeds / grass tufts at fence + post feet and along walls,
# stones along the berm feet, rubbish (cans, bottles), spent casings at the firing points, broken pallets, puddle decals.
# Ground heights come from downward traces in Range_Main (landscape / berms / slab / sandbags), then the actors are spawned into a
# fresh map that is saved and added to Range_Main (add_sublevels.py).   run.sh gpu build_detail.py
import json, math, os, random, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *

MAP = "/Game/Maps/Range_Detail"
DUMP = "C:/Users/confido_employee/ue_scripts/range/dump"
PHM = ROOT + "/PH"
DET = ROOT + "/Detail"
FOL = load(MAT + "/M_BR_Foliage")
rnd = random.Random(20261123)
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)


def ph_mesh(mid, name):
    return load("%s/%s/%s/StaticMeshes/%s" % (PHM, mid, mid, name))


def ph_tex(mid, name):
    return load("%s/%s/%s/Textures/%s" % (PHM, mid, mid, name))


# ------------------------------------------------------------------ materials
def foliage_mi(name, rgba, nrm, h_cm, tint=(1, 1, 1, 1), flutter=0.5, sway=0.02, clip=None):
    return make_mi("MI_Env2_" + name, FOL, scalars={"Roughness": 0.7, "Specular": 0.3, "Flutter": flutter, "FarAlphaBoost": 0.8, "NormalBlend": 0.15,
                                                    "CrownZ": h_cm * 0.4},
                   vectors={"BaseTint": tint, "WindPrm": (h_cm, h_cm * 0.6, sway, h_cm * 0.04), "Crown": (h_cm * 0.4, h_cm * 0.6, h_cm, 0.3),
                            "VarA": (0.85, 0.9, 0.8, 1), "VarB": (1.1, 1.05, 0.92, 1), "SubsurfaceTint": (0.75, 0.85, 0.4, 1)},
                   textures={"BaseColorTex": load(ROOT + "/Textures/" + rgba), "NormalTex": nrm}, folder=DET, clip=clip)


MI = {
    "grass": foliage_mi("GrassTuft", "T_grass_medium_02_RGBA", ph_tex("grass_medium_02", "grass_medium_02_nor_gl"), 16, (0.78, 0.82, 0.66, 1), 0.6, 0.03),
    "grass_dry": foliage_mi("GrassTuftDry", "T_grass_medium_02_dry_RGBA", ph_tex("grass_medium_02", "grass_medium_02_nor_gl"), 16, (0.85, 0.82, 0.7, 1), 0.6, 0.03),
    "nettle": foliage_mi("Nettle", "T_nettle_plant_RGBA", ph_tex("nettle_plant", "nettle_plant_nor_gl"), 18, (0.8, 0.85, 0.72, 1), 0.5, 0.02),
    "shrub": foliage_mi("Shrub02", "T_shrub_02_RGBA", ph_tex("shrub_02", "shrub_02_nor_gl"), 60, (0.82, 0.86, 0.72, 1), 0.6, 0.015),
    "dandelion": foliage_mi("Dandelion", "T_dandelion_01_RGBA", ph_tex("dandelion_01", "dandelion_01_nor_gl"), 16, (0.85, 0.88, 0.75, 1), 0.4, 0.02),
}


def prep_mesh(sm, mi, nanite=False):
    if sm is None:
        return None
    if mi is not None:
        for i in range(len(sm.static_materials)):
            sm.set_material(i, mi)
    set_nanite(sm, nanite)
    save(sm)
    return sm


GRASS = [prep_mesh(ph_mesh("grass_medium_02", "grass_medium_02_" + c), MI["grass"]) for c in "abcde"]
GRASS_DRY = []
for c in "ace":     # dry variants = duplicates with the straw texture
    dst = DET + "/SM_Env2_grass_dry_" + c
    if not eas or not eal.does_asset_exist(dst):
        eal.duplicate_asset(ph_mesh("grass_medium_02", "grass_medium_02_" + c).get_path_name(), dst)
    GRASS_DRY.append(prep_mesh(load(dst), MI["grass_dry"]))
NETTLE = [prep_mesh(ph_mesh("nettle_plant", "nettle_plant_%s_LOD0" % c), MI["nettle"]) for c in ("medium_a", "medium_b", "small_a", "small_b", "tall_a", "tall_b")]
DANDE = [prep_mesh(ph_mesh("dandelion_01", "dandelion_01_%s_LOD0" % c), MI["dandelion"]) for c in "abcde"]
SHRUB = [prep_mesh(ph_mesh("shrub_02", "shrub_02_" + c), MI["shrub"]) for c in "abcd"]
STONE = prep_mesh(ph_mesh("stone_01", "stone_01"), None, nanite=True)
CANS = [prep_mesh(ph_mesh("can_rusted", "can_rusted"), None, True)] + \
       [prep_mesh(ph_mesh("russian_food_cans_01", "russian_food_cans_01_" + c), None, True) for c in ("can_cond", "can_fish")]
BOTTLE = prep_mesh(ph_mesh("plastic_bottle_gallon", "plastic_bottle_gallon"), None, True)
BRASS = [load(p) for p in ("/Game/Range/Content/Dump/mm_meshes/mm_meshes/StaticMeshes/MM_048_spent_brass_Case556",
                           "/Game/Range/Content/Dump/mm_meshes/mm_meshes/StaticMeshes/MM_049_spent_brass_Case308",
                           "/Game/Range/Content/Dump/mm_meshes/mm_meshes/StaticMeshes/MM_050_spent_brass_Case9mm")]
PALLET = None
for a in eal.list_assets("/Game/Imported/Range/Models/structures/pallet", recursive=True, include_folder=False):
    if "/StaticMeshes/" in a:
        PALLET = load(a.split(".")[0]); break
CARTON = None
for a in eal.list_assets("/Game/Imported/Range/Models/props/cardboard_box_01", recursive=True, include_folder=False):
    if "/StaticMeshes/" in a:
        CARTON = load(a.split(".")[0]); break
for n_, m_ in (("grass", GRASS[0]), ("nettle", NETTLE[0]), ("dande", DANDE[0]), ("stone", STONE), ("can", CANS[0]), ("bottle", BOTTLE),
               ("brass", BRASS[0]), ("pallet", PALLET), ("carton", CARTON)):
    if m_ is None:
        L("ENV2D missing mesh %s" % n_); continue
    b = m_.get_bounding_box()
    L("ENV2D mesh %s %s size=(%.0f %.0f %.0f) cm" % (n_, m_.get_name(), b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z))


def mesh_h(m):
    b = m.get_bounding_box()
    return max(b.max.z - b.min.z, 1.0), b.min.z


# ------------------------------------------------------------------ placements (godot coords) -> traced ground
world = editor_world()
P = json.load(open(DUMP + "/places.json"))
T = json.load(open(DUMP + "/targets.json"))
pos = {}
for p in P:
    k = p["file"].split("/")[-1].split(".")[0]
    pos.setdefault(k, []).append(p["xf"])
GROUND_OK = ("Landscape", "Berm", "shed", "target_sandbag", "sandbag", "rubber_mat", "timber_backstop", "sleeper_wall", "pallet")


def ground(gx, gz, top=1.6, allow=GROUND_OK):
    """trace down from godot (gx, top, gz); returns (UE hit location, normal, actor label) on an allowed surface or None"""
    s = g2u(gx, top, gz); e = g2u(gx, -8.0, gz)
    hits = unreal.SystemLibrary.line_trace_multi(world, s, e, unreal.TraceTypeQuery.TRACE_TYPE_QUERY1, True, [],
                                                 unreal.DrawDebugTrace.NONE, True)
    for h in hits or []:
        t = h.to_tuple()
        act = t[9] if len(t) > 9 else None
        lab = act.get_actor_label() if act else ""
        if "shed" in lab and t[4].z > 60.0:     # never on the shed roof / walls (slab only)
            continue
        if any(a in lab for a in allow) or (act and isinstance(act, unreal.LandscapeProxy)):
            return t[4], t[7], lab        # impact point, impact normal
    return None


inst = {}      # key -> (mesh, [transforms], cull m, shadow)


def put(key, mesh, gx, gz, scale, yaw=None, tilt=8.0, sink=0.0, cull=60.0, shadow=True, top=1.6, allow=GROUND_OK, align=0.0):
    if mesh is None:
        return False
    g = ground(gx, gz, top, allow)
    if g is None:
        return False
    loc, nrm, lab = g
    yaw = rnd.uniform(0, 360) if yaw is None else yaw
    rot = unreal.Rotator(rnd.uniform(-tilt, tilt), rnd.uniform(-tilt, tilt), yaw)
    if align > 0.0 and nrm is not None:     # lean towards the surface normal (stones / cans on slopes)
        rot = unreal.Rotator(rot.roll + math.degrees(math.atan2(nrm.y, nrm.z)) * align,
                             rot.pitch - math.degrees(math.atan2(nrm.x, nrm.z)) * align, yaw)
    h, zmin = mesh_h(mesh)
    loc = unreal.Vector(loc.x, loc.y, loc.z - zmin * scale - sink * h * scale)
    inst.setdefault(key, (mesh, [], cull, shadow))[1].append(unreal.Transform(loc, rot, unreal.Vector(scale, scale, scale)))
    return True


def tufts(gx, gz, n, r0, r1, dry=0.3, nettle=0.25, dande=0.15, hscale=1.0):
    for _ in range(n):
        a = rnd.uniform(0, 2 * math.pi); r = rnd.uniform(r0, r1)
        x, z = gx + math.cos(a) * r, gz + math.sin(a) * r
        u = rnd.random()
        # scales from target heights (the Poly Haven clumps import at 13-16 cm)
        if u < nettle:
            m = rnd.randrange(len(NETTLE)); put("nettle%d" % m, NETTLE[m], x, z, rnd.uniform(35.0, 80.0) * hscale / mesh_h(NETTLE[m])[0], cull=45.0, shadow=False)
        elif u < nettle + dande:
            m = rnd.randrange(len(DANDE)); put("dande%d" % m, DANDE[m], x, z, rnd.uniform(1.0, 1.5), cull=35.0, shadow=False)
        elif rnd.random() < dry:
            m = rnd.randrange(len(GRASS_DRY)); put("grassdry%d" % m, GRASS_DRY[m], x, z, rnd.uniform(28.0, 55.0) * hscale / mesh_h(GRASS_DRY[m])[0], cull=55.0, sink=0.05, shadow=False)
        else:
            m = rnd.randrange(len(GRASS)); put("grass%d" % m, GRASS[m], x, z, rnd.uniform(25.0, 50.0) * hscale / mesh_h(GRASS[m])[0], cull=55.0, sink=0.05, shadow=False)


# fence posts: weeds hug the posts and the line between them (the mower cannot reach)
fence = [(xf[9], xf[11]) for xf in pos.get("modular_chainlink_fence", [])]
for i, (x, z) in enumerate(fence):
    tufts(x, z, rnd.randint(2, 4), 0.05, 0.45, dry=0.4)
    # half way to the nearest neighbour post
    nb = min((f for f in fence if f != (x, z)), key=lambda f: (f[0] - x) ** 2 + (f[1] - z) ** 2, default=None)
    if nb and (nb[0] - x) ** 2 + (nb[1] - z) ** 2 < 2.6 ** 2:
        # continuous unmown strip along the fence line (every ~0.3 m, +-0.3 m across)
        L_ = math.hypot(nb[0] - x, nb[1] - z); nx_, nz_ = -(nb[1] - z) / L_, (nb[0] - x) / L_
        for k in range(int(L_ / 0.3)):
            if rnd.random() < 0.7:
                t_ = (k + rnd.random()) * 0.3 / L_; o_ = rnd.uniform(-0.3, 0.3)
                tufts(x + (nb[0] - x) * t_ + nx_ * o_, z + (nb[1] - z) * t_ + nz_ * o_, 1, 0.0, 0.05, dry=0.45, nettle=0.12, dande=0.1)
# posts, poles, signs, stands, walls
for key, n0, n1, r1 in (("marker_post", 3, 5, 0.5), ("modular_electricity_poles", 4, 7, 0.8), ("fence_sign", 2, 4, 0.4),
                         ("barricade_wood", 3, 5, 0.9), ("sleeper_wall", 2, 4, 1.2), ("concrete_road_barrier_02", 2, 4, 0.9),
                         ("barrier_jersey", 2, 3, 0.9), ("container", 6, 10, 2.8), ("timber_backstop", 4, 7, 1.4),
                         ("rules_sign", 2, 3, 0.5), ("sandbag_stack", 2, 4, 0.8), ("paper_frame_100", 2, 3, 0.6),
                         ("paper_frame_060", 2, 3, 0.6), ("covered_car", 3, 5, 2.2)):
    for xf in pos.get(key, []):
        tufts(xf[9], xf[11], rnd.randint(n0, n1), 0.15, r1, dry=0.35)
for t in T:      # target stands (steel / paper): tufts at the legs, trampled in front (no tufts on the firing-line side)
    x, z = t["xf"][9], t["xf"][11]
    for _ in range(rnd.randint(2, 4)):
        a = rnd.uniform(math.pi * 1.1, math.pi * 1.9); r = rnd.uniform(0.25, 0.7)
        tufts(x + math.cos(a) * r, z + math.sin(a) * r, 1, 0.0, 0.1, dry=0.45, nettle=0.2)
# shed back wall (z ~ 8) and side walls (x ~ +-15.2): weed strip along the base
for i in range(140):
    x = rnd.uniform(-15.0, 15.0); tufts(x, 8.15 + rnd.uniform(0.0, 0.45), 1, 0.0, 0.05, dry=0.5, nettle=0.3)
for sx in (-15.35, 15.35):
    for i in range(14):
        tufts(sx + rnd.uniform(-0.25, 0.25) * (1 if sx > 0 else -1), rnd.uniform(-1.5, 7.8), 1, 0.0, 0.05, dry=0.5, nettle=0.3)

# stones: berm feet + scattered in the gravel at the firing line
for (x0, x1, z0, z1) in ((-13.5, -7.5, -32.0, -1.0), (-25.5, -19.5, -32.0, -1.0), (-27.2, -5.2, -37.25, -29.75), (-20.4, 2.0, -124.5, -107.5)):
    per = 2 * ((x1 - x0) + (z1 - z0))
    for i in range(int(per * 0.5)):
        u = rnd.uniform(0, per)
        if u < (x1 - x0): x, z = x0 + u, z0 - rnd.uniform(0.0, 0.8)
        elif u < 2 * (x1 - x0): x, z = x0 + u - (x1 - x0), z1 + rnd.uniform(0.0, 0.8)
        elif u < 2 * (x1 - x0) + (z1 - z0): x, z = x0 - rnd.uniform(0.0, 0.8), z0 + u - 2 * (x1 - x0)
        else: x, z = x1 + rnd.uniform(0.0, 0.8), z0 + u - 2 * (x1 - x0) - (z1 - z0)
        if rnd.random() < 0.55:
            put("stone", STONE, x, z, rnd.uniform(0.25, 0.9), tilt=25, sink=0.3, cull=90.0, align=0.6)
        if rnd.random() < 0.35:
            tufts(x, z, 1, 0.0, 0.3, dry=0.5, nettle=0.2)
for i in range(60):
    put("stone", STONE, rnd.uniform(-13.0, 13.0), rnd.uniform(-1.6, -4.5), rnd.uniform(0.12, 0.3), tilt=30, sink=0.35, cull=50.0)

# spent casings at each firing point (ejected to the right / forward of a right-handed shooter), on the slab and the gravel
nb = 0
for xf in pos.get("bench", []):
    bx, bz = xf[9], xf[11]
    for i in range(rnd.randint(35, 60)):
        x = bx + abs(rnd.gauss(0.9, 0.7)); z = bz + rnd.gauss(-0.2, 0.9)
        k = rnd.random()
        m = 0 if k < 0.5 else (1 if k < 0.8 else 2)
        if put("brass%d" % m, BRASS[m], x, z, 1.0, tilt=0.0, cull=25.0, shadow=False, top=0.8, allow=GROUND_OK):
            nb += 1
    # a few in front of the bench on the gravel
    for i in range(rnd.randint(6, 14)):
        m = rnd.randrange(3)
        put("brass%d" % m, BRASS[m], bx + rnd.uniform(-0.6, 1.8), bz + rnd.uniform(-2.8, -1.4), 1.0, tilt=0.0, cull=25.0, shadow=False)

# rubbish: around the bins, along the yard fence, near the backstops, shot-up cans on the target sandbags
def rubbish(x, z, k=1.0):
    u = rnd.random()
    if u < 0.55:
        m = rnd.randrange(len(CANS))
        if put("can%d" % m, CANS[m], x, z, rnd.uniform(0.9, 1.1) * k, tilt=90.0 if rnd.random() < 0.6 else 5.0, cull=45.0) and rnd.random() < 0.35:
            t_ = inst["can%d" % m][1][-1]       # some cans crushed flat
            t_.scale3d = unreal.Vector(1.1, 1.1, 0.35)
    elif u < 0.8:
        put("bottle", BOTTLE, x, z, rnd.uniform(0.55, 0.75), tilt=90.0 if rnd.random() < 0.5 else 4.0, cull=50.0)
    else:
        put("carton", CARTON, x, z, rnd.uniform(0.35, 0.6), tilt=12.0, sink=0.25, cull=50.0)


for (bx, bz) in ((-14.2, 6.6), (14.1, 6.5)):
    for i in range(rnd.randint(3, 5)):
        rubbish(bx + rnd.uniform(-1.3, 1.3), bz + rnd.uniform(-0.2, 1.5))
for i in range(22):
    rubbish(rnd.uniform(33.2, 33.8), rnd.uniform(-4.0, 28.0))
for i in range(16):
    rubbish(rnd.uniform(15.0, 26.0), rnd.uniform(6.0, 15.0))
for i in range(12):      # dropped at the firing line / gravel strip
    rubbish(rnd.uniform(-13.0, 13.0), rnd.uniform(-2.2, -4.5), 1.0)
for i in range(8):
    rubbish(rnd.uniform(-8.0, -1.0), rnd.uniform(-30.5, -27.0))
for xf in pos.get("target_sandbag", [])[::5]:
    m = rnd.randrange(len(CANS))
    put("can%d" % m, CANS[m], xf[9] + rnd.uniform(-0.1, 0.1), xf[11] + rnd.uniform(-0.1, 0.1), 1.0, tilt=3.0, cull=60.0, top=1.5,
        allow=("target_sandbag",))

# broken / leaning pallets
for (x, z, yaw, tilt) in ((33.4, 9.0, 90.0, 0.0), (-6.5, -29.5, 15.0, 0.0), (-14.6, 12.5, 0.0, 0.0)):
    put("pallet", PALLET, x, z, 1.0, yaw=yaw, tilt=3.0, cull=120.0)

# forest-edge mantle (prep_edge.py): shrubs + tall weeds stepping down from the tree line (breaks the "wall")
EDGE = json.load(open(HERE + "/ue/edge_points.json"))
for (x, z, d) in EDGE:
    if rnd.random() < 0.55:
        m = rnd.randrange(len(SHRUB))
        sh = mesh_h(SHRUB[m])[0]
        put("shrub%d" % m, SHRUB[m], x, z, rnd.uniform(70.0, 190.0) * (1.25 - d / 9.0) / sh, tilt=6.0, cull=180.0)
    tufts(x, z, rnd.randint(1, 3), 0.0, 1.2, dry=0.5, nettle=0.35, dande=0.05, hscale=1.4)

# ------------------------------------------------------------------ build the level
# Range_Detail is a streaming sublevel of Range_Main (already loaded above): edit it in place as the editor world
if eal.does_asset_exist(MAP):
    unreal.EditorLoadingAndSavingUtils.load_map(MAP)
    world2 = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    for a_ in unreal.GameplayStatics.get_all_actors_of_class(world2, unreal.Actor):
        if a_.get_actor_label().startswith("Detail_"):
            eas.destroy_actor(a_)
else:
    world2 = unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
total = 0
for key, (mesh, xs, cull, shadow) in sorted(inst.items()):
    a = eas.spawn_actor_from_class(unreal.Actor, unreal.Vector(0, 0, 0))
    a.set_actor_label("Detail_%s" % key); a.set_folder_path("Detail")
    comp = add_comp = None
    sds = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    handles = sds.k2_gather_subobject_data_for_instance(a)
    h, fail = sds.add_new_subobject(unreal.AddNewSubobjectParams(parent_handle=handles[0], new_class=unreal.InstancedStaticMeshComponent, blueprint_context=None))
    comp = unreal.SubobjectDataBlueprintFunctionLibrary.get_object(unreal.SubobjectDataBlueprintFunctionLibrary.get_data(h))
    comp.set_static_mesh(mesh)
    comp.set_editor_property("instance_end_cull_distance", int(cull * 100))
    comp.set_editor_property("cast_shadow", shadow)
    comp.set_editor_property("mobility", unreal.ComponentMobility.STATIC)
    comp.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
    comp.add_instances(xs, False, True)
    total += len(xs)
    L("ENV2D %s n=%d cull=%dm" % (key, len(xs), cull))
L("ENV2D total instances %d components %d" % (total, len(inst)))
import time
ok = False
for i in range(40):        # other UE processes (render agent -game runs) keep Range_Detail open: retry
    ok = unreal.EditorLoadingAndSavingUtils.save_map(world2, MAP)
    if ok:
        break
    L("ENV2D save retry %d" % i); time.sleep(20)
L("ENV2D saved %s ok=%s" % (MAP, ok))
L("ENV2D DONE")
