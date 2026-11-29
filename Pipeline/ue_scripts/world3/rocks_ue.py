# WORLD3 berm boulders: Poly Haven CC0 scanned boulders (fetch.py phmodel, 2K) imported as Nanite meshes to /Game/Range/Hero/Rocks,
# placed (ground-traced, partly embedded) along the feet of the near berms in a NEW sublevel /Game/Maps/Range_W3Hero
# (streamed AlwaysLoaded from Range_Main; listed in range/add_sublevels.py SUBS).  run.sh gpu rocks_ue.py
import json, math, os, random, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/world3")
import importlib, w3lib
importlib.reload(w3lib)
from w3lib import *

DL = "C:/Users/confido_employee/ue_assets_world/dl"
DEST = HERO + "/Rocks"
MAP = "/Game/Maps/Range_W3Hero"
IDS = ["namaqualand_boulder_05", "namaqualand_boulder_06", "boulder_01", "rock_07", "namaqualand_boulder_02"]
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
meshes = {}
for rid in IDS:
    d = DEST + "/" + rid
    if not eal.does_directory_exist(d):
        imp(DL + "/" + rid + "/" + rid + ".gltf", d)
    for a in eal.list_assets(d, recursive=True, include_folder=False):
        o = eal.load_asset(a.split(".")[0])
        if isinstance(o, unreal.StaticMesh):
            ns = o.get_editor_property("nanite_settings")
            if not ns.get_editor_property("enabled"):
                ns.set_editor_property("enabled", True)
                o.set_editor_property("nanite_settings", ns)
            bs = o.get_editor_property("body_setup")
            if bs:
                bs.set_editor_property("collision_trace_flag", unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
            o.set_editor_property("nanite_settings", ns)
            eal.save_loaded_asset(o)
            # material: Interchange glTF MI -> M_BR_PBR MI (ARM, DX normal)
            src = o.get_material(0)
            if isinstance(src, unreal.MaterialInstance):
                mi = mi_from_gltf(src, "MI_W3_Rock_" + rid)
                o.set_material(0, mi)
                eal.save_loaded_asset(o)
            bb = o.get_bounding_box()
            meshes[rid] = o
            L("W3ROCK mesh %s tris=%d size=(%.0f %.0f %.0f) cm nanite=%s" % (o.get_name(), o.get_num_triangles(0), bb.max.x - bb.min.x,
                                                                         bb.max.y - bb.min.y, bb.max.z - bb.min.z, o.get_editor_property("nanite_settings").get_editor_property("enabled")))
            break


def g2u(x, y, z):
    return unreal.Vector(-z * 100.0, x * 100.0, y * 100.0)


P = json.load(open(HERE + "/rocks_place.json"))        # prep_rocks.py (ground heights from the Godot heightmaps)
if eal.does_asset_exist(MAP):
    eal.delete_asset(MAP)
world = unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
placed = 0
for r in P:
    sm = meshes.get(r["id"])
    if sm is None:
        continue
    bb = sm.get_bounding_box()
    dims = [bb.max.x - bb.min.x, bb.max.y - bb.min.y, bb.max.z - bb.min.z]
    s = r["size"] * 100.0 / max(dims)
    sz = s * r["sq"]
    h = dims[2] * sz
    loc = g2u(r["x"], r["y"], r["z"])
    loc.z += -bb.min.z * sz - r["embed"] * h
    a = eas.spawn_actor_from_class(unreal.StaticMeshActor, loc, unreal.Rotator(r["tilt"][0], r["tilt"][1], r["yaw"]))
    a.static_mesh_component.set_static_mesh(sm)
    a.set_actor_scale3d(unreal.Vector(s, s, sz))
    a.set_actor_label("W3Rock_%02d_%s" % (placed, r["id"])); a.set_folder_path("W3/BermRocks")
    placed += 1
L("W3ROCK placed %d / %d" % (placed, len(P)))
ok = unreal.EditorLoadingAndSavingUtils.save_map(world, MAP)
L("W3ROCK saved %s %s" % (MAP, ok))
# stream it from Range_Main (AlwaysLoaded): range/add_sublevels.py (SUBS now lists Range_W3Hero)
import runpy
runpy.run_path("C:/Users/confido_employee/ue_scripts/range/add_sublevels.py")
L("W3ROCK DONE")
