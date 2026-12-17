# W14 ACADEMY step 5 (ue-py): Academy_Veg -- one actor per species (label Veg_<species>, like Range_Veg) with HISM components,
# instances from data/veg/*.bin (prep_veg.py). Component settings (cull bands, shadows, collision, WPO distance, shadow cache) are
# COPIED from Range_Veg's actors for the same meshes (read-only: Range_Veg is loaded, never saved); defaults below otherwise.
import array, json, sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/academy/ue")
import acalib as K
import unreal
from acalib import L

J = json.load(open(K.DATA + "/veg/veg.json"))
PROPS = ("instance_start_cull_distance", "instance_end_cull_distance", "cast_shadow", "world_position_offset_disable_distance",
         "shadow_cache_invalidation_behavior", "cast_dynamic_shadow", "affect_distance_field_lighting", "evaluate_world_position_offset")

# ------------------------------------------------------------------------------------------------ Range_Veg settings (read only)
# Loading Range_Veg costs ~7 GB (all of Range_Main's trees): only with data/veg_args.json {"ref": true}; the defaults below are
# Range's own (ue_scripts/range/build_veg.py BANDS / KIND: LOD0 collision only, shadows on trees + shrubs, none on grass).
import os
ARGS = json.load(open(K.DATA + "/veg_args.json")) if os.path.exists(K.DATA + "/veg_args.json") else {}
ref = {}
try:
    if not ARGS.get("ref"):
        raise RuntimeError("reference read disabled (data/veg_args.json ref)")
    unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Veg")
    for a in unreal.GameplayStatics.get_all_actors_of_class(K.world(), unreal.Actor):
        for c in a.get_components_by_class(unreal.HierarchicalInstancedStaticMeshComponent):
            m = c.get_editor_property("static_mesh")
            if m is None:
                continue
            d = {}
            for p in PROPS:
                try:
                    d[p] = c.get_editor_property(p)
                except Exception:
                    pass
            d["collision"] = c.get_collision_enabled()
            ref.setdefault(m.get_path_name().split(".")[0], d)
    L("ACA veg ref settings for %d meshes: %s" % (len(ref), sorted(ref)))
except Exception as ex:
    L("ACA veg ref read failed: %s" % ex)

DEFAULT = {  # kind -> (start m, end m, shadow, collision)
    "conifer": (0, 0, True, True), "broadleaf": (0, 0, True, True), "shrub": (0, 1500, True, False),
    "heather": (0, 1300, True, False), "grass": (0, 110, False, False), "lawn": (0, 70, False, False)}
SHRUB_BANDS = [(0, 0, 40), (1, 40, 150), (2, 150, 1500)]
PINE_BANDS = [(0, 0, 70), (1, 70, 250), (2, 250, 0)]

K.open_level("Academy_Veg")
K.clear(only_tag=False)


def read_xf(fn):
    a = array.array("f")
    a.frombytes(open(K.DATA + "/veg/" + fn, "rb").read())
    n = len(a) // 10
    return [unreal.Transform(unreal.Vector(a[i * 10], a[i * 10 + 1], a[i * 10 + 2]),
                             unreal.Quat(a[i * 10 + 3], a[i * 10 + 4], a[i * 10 + 5], a[i * 10 + 6]).rotator(),
                             unreal.Vector(a[i * 10 + 7], a[i * 10 + 8], a[i * 10 + 9])) for i in range(n)]


SDS = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)


def add_component(actor, cls):
    """add an instance component to an actor (editor), via the subobject data subsystem"""
    handles = SDS.k2_gather_subobject_data_for_instance(actor)
    root = handles[0]
    params = unreal.AddNewSubobjectParams(parent_handle=root, new_class=cls, blueprint_context=None)
    h, fail = SDS.add_new_subobject(params)
    data = unreal.SubobjectDataBlueprintFunctionLibrary.get_data(h)
    return unreal.SubobjectDataBlueprintFunctionLibrary.get_object(data)


total = 0
for s in J["species"]:
    sp, kind, n = s["id"], s["kind"], s["n"]
    if n == 0:
        continue
    xs = read_xf(s["file"])
    a = K.eas.spawn_actor_from_class(unreal.Actor, unreal.Vector(0, 0, 0))
    K.tagged(a, "Veg_%s" % sp, "Vegetation/" + kind)
    meshes = [(0, s["mesh"])] + [(i + 1, m) for i, m in enumerate(s.get("lods", []))]
    if len(meshes) == 3:
        bands = PINE_BANDS if kind == "conifer" else SHRUB_BANDS
    else:
        st, en, _, _ = DEFAULT[kind]
        bands = [(0, st, en)]
    for lod, c0, c1 in bands:
        mpath = meshes[lod][1]
        sm = K.load(mpath)
        if sm is None:
            unreal.log_warning("ACA veg mesh missing %s" % mpath); continue
        comp = add_component(a, unreal.HierarchicalInstancedStaticMeshComponent)
        comp.set_static_mesh(sm)
        r = ref.get(mpath)
        if r:
            for p in PROPS:
                if p in r:
                    try:
                        comp.set_editor_property(p, r[p])
                    except Exception:
                        pass
            comp.set_collision_enabled(r["collision"])
            src = "Range_Veg"
        else:
            st, en, shadow, coll = DEFAULT[kind]
            comp.set_editor_property("instance_start_cull_distance", int(c0 * 100))
            comp.set_editor_property("instance_end_cull_distance", int(c1 * 100))
            comp.set_editor_property("cast_shadow", shadow)
            if kind in ("grass", "lawn", "heather"):
                comp.set_editor_property("world_position_offset_disable_distance", 6000 if kind != "heather" else 15000)
            comp.set_collision_enabled(unreal.CollisionEnabled.QUERY_AND_PHYSICS if (coll and lod == 0) else unreal.CollisionEnabled.NO_COLLISION)
            src = "default"
        comp.set_editor_property("mobility", unreal.ComponentMobility.STATIC)
        B = 20000
        for i in range(0, len(xs), B):
            comp.add_instances(xs[i:i + B], False, True)
        L("ACA veg %s %s lod%d n=%d cull %s-%s (%s)" % (kind, sp, lod, len(xs), comp.get_editor_property("instance_start_cull_distance"),
                                                     comp.get_editor_property("instance_end_cull_distance"), src))
    total += len(xs)
K.save_level("Academy_Veg")
L("ACA_VEG_DONE instances=%d" % total)
