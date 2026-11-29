# VEG2 step 2: tree / shrub LOD bands in /Game/Maps/Range_Veg (edited IN PLACE; Range_Veg was built by ue_scripts/range/build_veg.py).
#  * per-band leaf MIs (children of the species leaf MI) + per-lod bark MIs get the "Band" switch parameter:
#    LOD0 hides beyond, LOD1 hides inside a per-instance random threshold (D +- W/2) -> no visible band line, exact handover
#    (done in the wind WPO by collapsing the instance onto its pivot; shadow passes keep both)
#  * HISM cull ranges overlap the switch window; LOD1 -> Nanite LOD2 overlaps 40-60 m (no hard pop line)
#  * WPO only where needed (band0 + band1 up to the switch window); far Nanite band static
#   run.sh gpu build_veg2.py
import os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/veg2")
import importlib, v2lib
importlib.reload(v2lib)
from v2lib import *
import json as _json

MAP = "/Game/Maps/Range_Veg"
MI_DIR = "/Game/Range/Content/MI"
MAN = manifest()
#            switch01 centre, width ; band1 end ; band2 start  (cm)
BANDS = {"conifer": (7000, 2000, 27000, 23000), "broadleaf": (7000, 2000, 27000, 23000), "shrub": (4000, 1200, 16500, 13500)}


def band_params(kind, lod):
    d, w, e1, s2 = BANDS[kind]
    if lod == 0:
        return (d, w, 1.0, 0.0)
    if lod == 1:
        return (d, w, -1.0, 0.0)
    return (0.0, 0.0, 0.0, 0.0)


def band_mi(parent, lod, kind):
    name = parent.get_name() + "_b%d" % lod
    path = MI_DIR + "/" + name
    mi = load(path)
    if mi is None:
        mi = AT.create_asset(name, MI_DIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    MEL.set_material_instance_vector_parameter_value(mi, "Band", unreal.LinearColor(*band_params(kind, lod)))
    MEL.update_material_instance(mi)
    save(mi)
    return mi


# ---------------------------------------------------------------- meshes: band materials
for sid, a in MAN.items():
    kind = a["kind"]
    if kind not in BANDS:
        continue
    for lod in (0, 1, 2):
        sm = load("/Game/Range/Content/Veg/SM_BR_%s_LOD%d" % (sid, lod))
        if sm is None:
            continue
        changed = False
        for i, s in enumerate(sm.static_materials):
            mi = s.material_interface
            if not isinstance(mi, unreal.MaterialInstanceConstant):
                continue
            par = mi.get_editor_property("parent")
            pname = par.get_name() if par else ""
            if pname == "M_BR_Foliage" or pname.startswith("MI_BR_Veg_"):
                base = mi if pname == "M_BR_Foliage" else par
                bmi = band_mi(base, lod, kind)
                if bmi.get_path_name() != mi.get_path_name():
                    sm.set_material(i, bmi)
                    changed = True
            elif pname == "M_BR_VegBark":
                MEL.set_material_instance_vector_parameter_value(mi, "Band", unreal.LinearColor(*band_params(kind, lod)))
                MEL.update_material_instance(mi)
                save(mi)
        if changed:
            save(sm)
        L("VEG2B mesh %s lod%d mats=%s" % (sid, lod, [s.material_interface.get_name() for s in sm.static_materials if s.material_interface]))

def set_rigid(c, wpo):
    """VSM: wind WPO would invalidate the cached shadow pages of every swaying tree each frame (~1.5 ms); RIGID keeps the
    cache (shadows do not sway; the sway is <= ~15 cm at the tree top)."""
    if not wpo:
        return
    try:
        c.set_editor_property("shadow_cache_invalidation_behavior", unreal.ShadowCacheInvalidationBehavior.RIGID)
    except Exception as ex:
        L("VEG2B rigid n/a: %s" % ex)


# ---------------------------------------------------------------- level: HISM ranges / WPO
unreal.EditorLoadingAndSavingUtils.load_map(MAP)
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
tot = 0
for act in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    lab = act.get_actor_label()
    if not lab.startswith("Veg_"):
        continue
    sid = lab[4:]
    if sid not in MAN or MAN[sid]["kind"] not in BANDS:
        continue
    d, w, e1, s2 = BANDS[MAN[sid]["kind"]]
    for c in act.get_components_by_class(unreal.HierarchicalInstancedStaticMeshComponent):
        nm = c.static_mesh.get_name()
        lod = int(nm[-1])
        if lod == 0:
            c0, c1, wpo, wpod = 0, d + w // 2, True, d + w // 2 + 500
        elif lod == 1:
            c0, c1, wpo, wpod = d - w // 2, e1, True, d + w // 2 + 500
        else:
            c0, c1, wpo, wpod = s2, (150000 if MAN[sid]["kind"] == "shrub" else 0), False, 0
        c.set_editor_property("instance_start_cull_distance", int(c0))
        c.set_editor_property("instance_end_cull_distance", int(c1))
        c.set_editor_property("evaluate_world_position_offset", wpo)
        c.set_editor_property("world_position_offset_disable_distance", int(wpod))
        set_rigid(c, wpo)
        tot += c.get_instance_count()
        L("VEG2B hism %s %s n=%d cull %d-%d wpo=%s/%d" % (lab, nm, c.get_instance_count(), c0, c1, wpo, wpod))
# ---------------------------------------------------------------- understory shrubs (prep_understory.py)
import array as _array
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
for a_ in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    if a_.get_actor_label().startswith("VegU_"):
        eas.destroy_actor(a_)
UJ = _json.load(open(HERE + "/ue/under.json")) if os.path.exists(HERE + "/ue/under.json") else {"species": []}
d, w, e1, s2 = BANDS["shrub"]
for s_ in UJ["species"]:
    buf = _array.array("f")
    with open(HERE + "/ue/" + s_["file"], "rb") as f_:
        buf.frombytes(f_.read())
    n = len(buf) // 10
    xs = [unreal.Transform(unreal.Vector(buf[i * 10], buf[i * 10 + 1], buf[i * 10 + 2]),
                           unreal.Quat(buf[i * 10 + 3], buf[i * 10 + 4], buf[i * 10 + 5], buf[i * 10 + 6]).rotator(),
                           unreal.Vector(buf[i * 10 + 7], buf[i * 10 + 8], buf[i * 10 + 9])) for i in range(n)]
    act = eas.spawn_actor_from_class(unreal.Actor, unreal.Vector(0, 0, 0))
    act.set_actor_label("VegU_" + s_["id"])
    act.set_folder_path("Vegetation/understory")
    for lod in (0, 1, 2):
        sm = load("/Game/Range/Content/Veg/SM_BR_%s_LOD%d" % (s_["id"], lod))
        c = add_component(act, unreal.HierarchicalInstancedStaticMeshComponent)
        c.set_static_mesh(sm)
        c0, c1, wpo, wpod = [(0, d + w // 2, True, d + w // 2 + 500), (d - w // 2, e1, True, d + w // 2 + 500), (s2, 150000, False, 0)][lod]
        c.set_editor_property("instance_start_cull_distance", int(c0))
        c.set_editor_property("instance_end_cull_distance", int(c1))
        c.set_editor_property("evaluate_world_position_offset", wpo)
        c.set_editor_property("world_position_offset_disable_distance", int(wpod))
        set_rigid(c, wpo)
        c.set_editor_property("mobility", unreal.ComponentMobility.STATIC)
        c.set_editor_property("cast_shadow", lod < 2)
        c.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
        for i in range(0, n, 20000):
            c.add_instances(xs[i:i + 20000], False, True)
    L("VEG2B understory %s n=%d" % (s_["id"], n))

# ---------------------------------------------------------------- ground cover LOD triplets (Godot range_cover.gd: L0/L1/L2 meshes
# with visibility ranges [0,e0], [e0,e1], [e1,e2]); the first port drew all three from 0 m (triple overdraw) and kept L2 to
# 1.26 km. Fix: consecutive bands, L2 capped at 70 m (sub-pixel beyond).
VJ = _json.load(open(RANGE + "/ue/veg.json"))
cov = [s_ for s_ in VJ["species"] if s_["kind"] == "ground" and "_cover_" in s_["id"]]
cov.sort(key=lambda s_: s_["id"])
acts = {a_.get_actor_label(): a_ for a_ in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor) if a_.get_actor_label().startswith("Veg_MM_")}
for gi in range(0, len(cov) - 2, 3):
    trip = cov[gi:gi + 3]
    ends = [t_["vis"] for t_ in trip]
    if not (ends[0] < ends[1] < ends[2]):
        L("VEG2B WARN cover triplet not ascending %s %s" % ([t_["id"] for t_ in trip], ends))
        continue
    e = [ends[0] * 100.0, min(ends[1], 45.0) * 100.0, min(ends[2], 70.0) * 100.0]
    st_ = [0.0, e[0], e[1]]
    for k, t_ in enumerate(trip):
        a_ = acts.get("Veg_" + t_["id"])
        if a_ is None:
            continue
        for c in a_.get_components_by_class(unreal.HierarchicalInstancedStaticMeshComponent):
            c.set_editor_property("instance_start_cull_distance", int(st_[k]))
            c.set_editor_property("instance_end_cull_distance", int(max(e[k], st_[k] + 100)))
    L("VEG2B cover %s bands %s" % (trip[0]["id"], [(int(st_[k]), int(e[k])) for k in range(3)]))
# ---------------------------------------------------------------- floating ground scatter (prep_floaters.py)
FL = _json.load(open(HERE + "/ue/floaters.json")) if os.path.exists(HERE + "/ue/floaters.json") else {}
cnt0 = {s_["id"]: s_["count"] for s_ in VJ["species"]}
nrem = 0
for sid_, idx in FL.items():
    a_ = acts.get("Veg_" + sid_)
    if a_ is None:
        continue
    for c in a_.get_components_by_class(unreal.HierarchicalInstancedStaticMeshComponent):
        if c.get_instance_count() == cnt0.get(sid_, -1):      # idempotent: only on the original instance set
            c.remove_instances(sorted(idx, reverse=True))
            nrem += len(idx)
L("VEG2B removed %d floating scatter instances" % nrem)
ok = save_map(world, MAP)
L("VEG2B saved %s ok=%s instances(tree/shrub hism)=%d" % (MAP, ok, tot))
L("VEG2B DONE")
