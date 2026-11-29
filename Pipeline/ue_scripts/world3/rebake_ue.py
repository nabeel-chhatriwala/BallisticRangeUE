# WORLD3: import the 2x re-baked structure glbs (blender/world_hero/rebake.py -> ue_assets_world/glb/<name>.glb) to
# /Game/Range/Hero/Rebake/<name>, then in Range_Structures swap every actor using /Game/Imported/Range/Models/structures/<name>/
# StaticMeshes/<mesh> to the new mesh of the same name (component material overrides kept) and point those MIs (MI_BR_*) at the
# new atlases. Old values -> swaps.json / props_backup.json.  W3SHOTS=<name,name> limits the set.   run.sh gpu rebake_ue.py
import json, os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/world3")
import importlib, w3lib
importlib.reload(w3lib)
from w3lib import *
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/range")
import collision_policy
importlib.reload(collision_policy)

GLB = "C:/Users/confido_employee/ue_assets_world/glb"
ARGS = json.load(open(HERE + "/_args.json")) if os.path.exists(HERE + "/_args.json") else {}
ONLY = [s for s in (ARGS.get("shots") or "").split(",") if s]
BK = HERE + "/props_backup.json"
backup = json.load(open(BK)) if os.path.exists(BK) else {}
names = sorted(f[:-4] for f in os.listdir(GLB) if f.endswith(".glb") and not f.startswith("w3_"))
if ONLY:
    names = [n for n in names if n in ONLY]
new_sm = {}          # old mesh path -> new StaticMesh
new_tex = {}         # old mesh path -> {param: texture} per slot index
for n in names:
    dest = HERO + "/Rebake/" + n
    if eal.does_directory_exist(dest):
        eal.delete_directory(dest)
    objs = imp(GLB + "/" + n + ".glb", dest)
    for p in objs:
        sm = eal.load_asset(p)
        if not isinstance(sm, unreal.StaticMesh):
            continue
        old = "/Game/Imported/Range/Models/structures/%s/StaticMeshes/%s" % (n, sm.get_name())
        osm = eal.load_asset(old) if eal.does_asset_exist(old) else None
        if osm is None:
            L("W3RB WARN no old mesh for %s" % old); continue
        if osm.get_num_sections(0) != sm.get_num_sections(0) or len(osm.static_materials) != len(sm.static_materials):
            L("W3RB WARN slot mismatch %s old %d new %d" % (old, len(osm.static_materials), len(sm.static_materials)))
        ns = sm.get_editor_property("nanite_settings")
        ns.set_editor_property("enabled", osm.get_editor_property("nanite_settings").get_editor_property("enabled"))
        sm.set_editor_property("nanite_settings", ns)
        bs = sm.get_editor_property("body_setup")
        if bs:
            bs.set_editor_property("collision_trace_flag", unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
        eal.save_loaded_asset(sm)
        new_sm[old] = sm
        slots = {}
        for i in range(len(sm.static_materials)):
            src = sm.get_material(i)
            if isinstance(src, unreal.MaterialInstance):
                t, s, v, par = brlib.gltf_params(src)
                mr = t.get("MetallicRoughnessTexture")
                if mr:
                    mr.set_editor_property("srgb", False)
                    mr.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
                    eal.save_loaded_asset(mr)
                slots[i] = {"BaseColorTex": t.get("BaseColorTexture"), "ARMTex": mr, "NormalTex": t.get("NormalTexture")}
        new_tex[old] = slots
        bo, bn = osm.get_bounding_box(), sm.get_bounding_box()
        L("W3RB mesh %s  bbox old (%.0f %.0f %.0f)-(%.0f %.0f %.0f) new (%.0f %.0f %.0f)-(%.0f %.0f %.0f)" % (
            sm.get_name(), bo.min.x, bo.min.y, bo.min.z, bo.max.x, bo.max.y, bo.max.z, bn.min.x, bn.min.y, bn.min.z, bn.max.x, bn.max.y, bn.max.z))

unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Structures")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
swaps = load_swaps()
done_mi = set()
n_act = 0
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.StaticMeshActor):
    c = a.static_mesh_component
    sm = c.static_mesh
    if sm is None:
        continue
    op = pathname(sm)
    # actors already swapped earlier: find their original mesh in swaps.json
    key = "%s|0|mesh" % a.get_actor_label()
    orig = swaps.get(key, {}).get("old", op)
    if orig not in new_sm:
        continue
    nsm = new_sm[orig]
    record(swaps, a.get_actor_label(), 0, "mesh", op, pathname(nsm))
    mats = [c.get_material(i) for i in range(c.get_num_materials())]
    c.set_static_mesh(nsm)
    for i, m in enumerate(mats):
        if m is not None:
            c.set_material(i, m)
        if isinstance(m, unreal.MaterialInstanceConstant) and i in new_tex[orig] and m.get_path_name() not in done_mi:
            done_mi.add(m.get_path_name())
            mp = pathname(m)
            cur = {str(p.parameter_info.name): p.parameter_value for p in m.get_editor_property("texture_parameter_values")}
            for param, t in new_tex[orig][i].items():
                if t is None or param not in cur:
                    continue
                backup.setdefault(mp, {}).setdefault(param, pathname(cur.get(param)))
                MEL.set_material_instance_texture_parameter_value(m, param, t)
            MEL.update_material_instance(m)
            eal.save_loaded_asset(m)
            L("W3RB MI %s <- %s" % (m.get_name(), {k: (v.get_name() if v else None) for k, v in new_tex[orig][i].items()}))
    n_act += 1
L("W3RB swapped %d actors, %d MIs" % (n_act, len(done_mi)))
collision_policy.apply(world, save_meshes=True, log=L)
save_swaps(swaps)
json.dump(backup, open(BK, "w"), indent=1)
ok = unreal.EditorLoadingAndSavingUtils.save_map(world, "/Game/Maps/Range_Structures")
L("W3RB saved %s" % ok)
