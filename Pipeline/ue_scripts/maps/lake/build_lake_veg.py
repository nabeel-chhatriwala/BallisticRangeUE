# W14 LAKE step (ue-py-gpu): Lake_Veg from out/veg.json (prep_veg.py). One Actor per group/species with HISM components
# in camera-distance bands like Range_Veg (ENV2): full-detail Nanite Poly Haven trees (SM_Env2_*) 0-250 m with collision for
# every instance, the Nanite LOD2 card tree (SM_BR_*_LOD2) beyond. The rifleman's forest edge uses full-detail trees with no
# band (seen at 534 m through a 25x scope). Reeds / grass / flowers: no collision (bullets pass, classify passThrough).
import json, math, sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/lake")
import importlib, lakelib
importlib.reload(lakelib)
from lakelib import *

eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
VJ = json.load(open(HERE + "/out/veg.json"))
VEG = "/Game/Range/Content/Veg"; ENV = "/Game/Range/Content/Env2/Trees"
NEAR = {"broad_a": ENV + "/SM_Env2_broad_a", "broad_b": ENV + "/SM_Env2_broad_b", "fir_a": ENV + "/SM_Env2_fir_a", "fir_b": ENV + "/SM_Env2_fir_b_v2"}
KEEP = ('WorldSettings', 'Brush', 'DefaultPhysicsVolume', 'LevelBounds', 'GameplayDebuggerPlayerManager', 'AbstractNavData')
TAG = "LakeMapW14"   # NOT "BRLake": that tag marks the BRWater lake actor (destruction + the shot pipeline skip it)
_m = {}


def mesh(p):
    if p not in _m:
        _m[p] = unreal.load_asset(p) if eal.does_asset_exist(p) else None
        if _m[p] is None:
            L("LAKEV WARN missing mesh %s" % p)
    return _m[p]


def height_of(m):
    b = m.get_bounds()
    return b.box_extent.z * 2.0 / 100.0


def add_component(actor, cls, name):
    so = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    root = so.k2_gather_subobject_data_for_instance(actor)[0]
    h, fail = so.add_new_subobject(unreal.AddNewSubobjectParams(parent_handle=root, new_class=cls))
    so.rename_subobject(h, unreal.Text(name))
    return unreal.SubobjectDataBlueprintFunctionLibrary.get_object(unreal.SubobjectDataBlueprintFunctionLibrary.get_data(h))


def xforms(items, ref_h, size_is_height=True, tilt=0.0):
    out = []
    for it in items:
        x, y, z, yaw, s = it
        sc = s / ref_h if size_is_height else s
        out.append(unreal.Transform(V(x * 100.0, y * 100.0, z * 100.0), R(0.0, 0.0, yaw), V(sc, sc, sc)))
    return out


def actor(label, folder):
    a = eas.spawn_actor_from_class(unreal.Actor, V(0, 0, 0))
    a.set_actor_label(label); a.set_folder_path(folder)
    a.tags = [TAG]
    return a


def hism(a, name, m, xf, start_m, end_m, shadow, coll, wpo_m=0.0):
    c = add_component(a, unreal.HierarchicalInstancedStaticMeshComponent, name)
    c.set_static_mesh(m)
    c.set_editor_property("mobility", unreal.ComponentMobility.STATIC)
    c.set_editor_property("instance_start_cull_distance", int(start_m * 100))
    c.set_editor_property("instance_end_cull_distance", int(end_m * 100))
    c.set_editor_property("cast_shadow", shadow)
    if wpo_m > 0:
        try:
            c.set_editor_property("world_position_offset_disable_distance", int(wpo_m * 100))
        except Exception as ex:
            L("LAKEV wpo dist: %s" % ex)
    if not coll:
        c.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
    B = 20000
    for i in range(0, len(xf), B):
        c.add_instances(xf[i:i + B], False, True)
    return c


assert unreal.EditorLoadingAndSavingUtils.load_map(SUB["Veg"]), SUB["Veg"]
w = ues.get_editor_world()
for a in unreal.GameplayStatics.get_all_actors_of_class(w, unreal.Actor):
    if a.get_class().get_name() not in KEEP:
        eas.destroy_actor(a)
tot = 0
# ---------------------------------------------------------------- trees (bands)
for sp, items in VJ["trees"].items():
    if not items:
        continue
    near = mesh(NEAR.get(sp, VEG + "/SM_BR_%s_LOD0" % sp)); far = mesh(VEG + "/SM_BR_%s_LOD2" % sp)
    ref = mesh(VEG + "/SM_BR_%s_LOD0" % sp)
    h = height_of(ref)
    xf = xforms(items, h)
    a = actor("Veg_%s" % sp, "Vegetation/Forest")
    if sp in NEAR:
        hism(a, "Near", near, xf, 0, 250, True, True, 25.0)
    else:
        hism(a, "LOD0", near, xf, 0, 70, True, True, 25.0)
        hism(a, "LOD1", mesh(VEG + "/SM_BR_%s_LOD1" % sp), xf, 70, 250, True, False)
    hism(a, "Far", far, xf, 230, 2500, True, False)
    tot += len(items)
    L("LAKEV trees %s n=%d ref height %.1f m" % (sp, len(items), h))
# ---------------------------------------------------------------- rifleman's forest edge: full detail at any distance
a = actor("Veg_EdgeRifleman", "Vegetation/ThreatEdge")
for sp, items in VJ["edge_trees"].items():
    if not items:
        continue
    near = mesh(NEAR.get(sp, VEG + "/SM_BR_%s_LOD0" % sp)); h = height_of(mesh(VEG + "/SM_BR_%s_LOD0" % sp))
    hism(a, "Edge_%s" % sp, near, xforms(items, h), 0, 0, True, True, 30.0)
    tot += len(items)
for sp, items in VJ["edge_shrubs"].items():
    if not items:
        continue
    m0 = mesh(VEG + "/SM_BR_%s_LOD0" % sp); h = height_of(m0)
    hism(a, "EdgeShrub_%s" % sp, m0, xforms(items, h), 0, 0, True, sp == "sapling", 30.0)
    tot += len(items)
# ---------------------------------------------------------------- park limes (clipped, full detail, always)
m = mesh(NEAR["broad_a"]); h = height_of(mesh(VEG + "/SM_BR_broad_a_LOD0"))
a = actor("Veg_broad_a_Limes", "Vegetation/Park")
hism(a, "Limes", m, xforms(VJ["limes"], h), 0, 0, True, True, 40.0)
tot += len(VJ["limes"])
# ---------------------------------------------------------------- shrubs (bands like Range_Veg)
for sp, items in VJ["shrubs"].items():
    if not items:
        continue
    h = height_of(mesh(VEG + "/SM_BR_%s_LOD0" % sp)); xf = xforms(items, h)
    a = actor("Veg_%s" % sp, "Vegetation/Shrubs")
    hism(a, "LOD0", mesh(VEG + "/SM_BR_%s_LOD0" % sp), xf, 0, 40, True, sp == "sapling", 25.0)
    hism(a, "LOD1", mesh(VEG + "/SM_BR_%s_LOD1" % sp), xf, 40, 150, True, False)
    hism(a, "LOD2", mesh(VEG + "/SM_BR_%s_LOD2" % sp), xf, 150, 1500, False, False)
    tot += len(items)
# ---------------------------------------------------------------- reeds (helper meshes; skipped until imported)
a = actor("Reeds_Shore", "Vegetation/Reeds")
for mp, items in VJ["reeds"].items():
    m = mesh("%s/Meshes/Props/%s/%s/StaticMeshes/%s" % (LAKE, mp, mp, mp))
    if m is None or not items:
        continue
    hism(a, mp, m, xforms(items, 1.0, False), 0, 1200, True, False, 60.0)
    tot += len(items)
# ---------------------------------------------------------------- hand-placed grass around the far-shore threat spots
# The VEG2 grass MIs shrink the clumps away by camera distance (M_BR_Grass GrassPrm.y/.z = fade 42-55 m for meadow): LAKE's
# own MIs of M_BR_Grass (/Game/BRMaps/Lake/Veg) fade at 850-950 m instead, set as component overrides (shared meshes untouched).
LVEG = LAKE + "/Veg"
ensure_dir(LVEG)


def grass_mi(mesh_name):
    kind = "lawn" if "lawn" in mesh_name else ("meadow" if "meadow" in mesh_name else "weed")
    name = "MI_Lake_Grass_" + mesh_name.replace("grass_", "")
    path = LVEG + "/" + name
    mi = unreal.load_asset(path) if eal.does_asset_exist(path) else \
        AT.create_asset(name, LVEG, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, unreal.load_asset("/Game/Range/Materials/M_BR_Grass"))
    mead = 1.0 if kind == "meadow" else (0.4 if kind == "weed" else 0.0)
    MEL.set_material_instance_scalar_parameter_value(mi, "Mead", mead)
    MEL.set_material_instance_scalar_parameter_value(mi, "Dry", 0.0)
    MEL.set_material_instance_vector_parameter_value(mi, "Tint", unreal.LinearColor(1, 1, 1, 1))
    MEL.set_material_instance_vector_parameter_value(mi, "GrassPrm", unreal.LinearColor(0.25 if kind != "lawn" else 0.12, 85000.0, 95000.0,
                                                                                       0.35 if mead == 0.0 else 0.0))
    MEL.update_material_instance(mi)
    save(mi)
    return mi


a = actor("Grass_FarShore", "Vegetation/Grass")
for i, (mp, items) in enumerate(VJ["grass"].items()):
    m = mesh(mp)
    if m is None or not items:
        continue
    c = hism(a, "Grass%d" % i, m, xforms(items, 1.0, False), 0, 950, False, False, 60.0)
    c.set_material(0, grass_mi(mp.rsplit("/", 1)[-1]))
    tot += len(items)
# ---------------------------------------------------------------- flower beds
a = actor("Flowers_Park", "Vegetation/Park")
for i, (mp, items) in enumerate(VJ["flowers"].items()):
    m = mesh(mp)
    if m is None or not items:
        continue
    hism(a, "Flowers%d" % i, m, xforms(items, 1.0, False), 0, 150, False, False, 0.0)
    tot += len(items)
for i in range(10):
    if unreal.EditorLoadingAndSavingUtils.save_map(w, SUB["Veg"]):
        break
    import time; time.sleep(5)
L("LAKEV total instances %d" % tot)
L("LAKE_VEG_DONE")
