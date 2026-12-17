# W14 LAKE step (ue-py-gpu): materials, mesh import, and the placement of Lake_Structures / Lake_Clutter.
#   steps (out/props_steps.txt, default all): mats, meshes, structures, clutter
#   mats       lake_mats.json + the helper manifest's slots -> /Game/BRMaps/Lake/Materials/MI_* (parent M_BR_PBR)
#   meshes     ue_assets_w14/lake/arch/*.glb (out/structs.json) -> /Game/BRMaps/Lake/Meshes/Arch/...,
#              ue_assets_w14/lake/gen/*.glb (gen/manifest.json) -> /Game/BRMaps/Lake/Meshes/Props/...  (Nanite, collision)
#   structures Lake_Structures: kit hotel + villa, quay, pier, boathouse, kiosk, cabins, shed, hunter's stand, fountain
#   clutter    Lake_Clutter: kit props (benches, lamps, vehicles), boats, bales, mower, campsite, flags, railing
# Every placed actor: a separate StaticMeshActor, tag BRLake (+ the spec's tags), outliner folder per group.
import hashlib, json, os, sys, time
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/lake")
import importlib, lakelib
importlib.reload(lakelib)
from lakelib import *

les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
ESL = unreal.EditorStaticMeshLibrary
ASSETS_W = "C:/Users/confido_employee/ue_assets_w14/lake"
MATS = LAKE + "/Materials"; TEXD = LAKE + "/Textures"; ARCH = LAKE + "/Meshes/Arch"; PROPS = LAKE + "/Meshes/Props"
PBR = "/Game/Range/Materials/M_BR_PBR"
TAG = "LakeMapW14"   # NOT "BRLake": that tag marks the BRWater lake actor (destruction + the shot pipeline skip it)
_sf = HERE + "/out/props_steps.txt"
STEPS = (open(_sf).read().strip() if os.path.exists(_sf) else "mats,meshes,structures,clutter").split(",")
L("LAKEP steps %s" % STEPS)
S = json.load(open(HERE + "/out/structs.json"))
GENMAN = {}
if os.path.exists(ASSETS_W + "/gen/manifest.json"):
    GENMAN = json.load(open(ASSETS_W + "/gen/manifest.json"))
for d in (MATS, TEXD, ARCH, PROPS):
    ensure_dir(d)


def world():
    return ues.get_editor_world()


# ================================================================================================ materials
def ph_tex(pid):
    out = {}
    base = "%s/ph/%s/%s" % (ASSETS_W, pid, pid)
    for k, sfx, kind in (("D", "diff", "d"), ("N", "nor_gl", "n"), ("ARM", "arm", "m")):
        path = "%s/%s/T_%s_%s" % (TEXD, pid, pid, k)
        if eal.does_asset_exist(path):
            out[k] = unreal.load_asset(path); continue
        src = "%s_%s_2k.jpg" % (base, sfx)
        if not os.path.exists(src):
            L("LAKEP WARN missing %s" % src); continue
        t = unreal.AssetImportTask()
        t.filename = src; t.destination_path = TEXD + "/" + pid; t.destination_name = "T_%s_%s" % (pid, k)
        t.automated = True; t.save = False; t.replace_existing = True
        AT.import_asset_tasks([t])
        tx = unreal.load_asset(path)
        if kind == "d":
            tx.set_editor_property("srgb", True)
        elif kind == "n":
            tx.set_editor_property("srgb", False)
            tx.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
            tx.set_editor_property("flip_green_channel", True)
        else:
            tx.set_editor_property("srgb", False)
            tx.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
        tx.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
        save(tx)
        out[k] = tx
    return out


def make_mi(name, d):
    path = MATS + "/" + name
    mi = unreal.load_asset(path) if eal.does_asset_exist(path) else \
        AT.create_asset(name, MATS, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, unreal.load_asset(PBR))
    tint = list(d.get("tint", [1, 1, 1])) + [1.0]
    sc = {"UVScale": d.get("uv", 1.0), "Roughness": d.get("rough", 0.8), "Metallic": d.get("metal", 0.0), "AOStrength": 1.0,
          "NormalStrength": 1.0, "UseBaseTex": 0.0, "UseARM": 0.0}
    if d.get("tex"):
        tx = ph_tex(d["tex"])
        if "D" in tx:
            MEL.set_material_instance_texture_parameter_value(mi, "BaseColorTex", tx["D"]); sc["UseBaseTex"] = 1.0
        if "ARM" in tx:
            MEL.set_material_instance_texture_parameter_value(mi, "ARMTex", tx["ARM"]); sc["UseARM"] = 1.0
        if "N" in tx:
            MEL.set_material_instance_texture_parameter_value(mi, "NormalTex", tx["N"])
        else:
            sc["NormalStrength"] = 0.0
    else:
        sc["NormalStrength"] = 0.0
    for k, v in sc.items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
    MEL.set_material_instance_vector_parameter_value(mi, "BaseTint", unreal.LinearColor(*tint[:4]))
    if d.get("twoSided"):
        try:
            bo = mi.get_editor_property("base_property_overrides")
            bo.set_editor_property("override_two_sided", True); bo.set_editor_property("two_sided", True)
            mi.set_editor_property("base_property_overrides", bo)
        except Exception as ex:
            L("LAKEP twoSided %s: %s" % (name, ex))
    MEL.update_material_instance(mi)
    save(mi)
    return mi


def all_mat_defs():
    defs = {k: v for k, v in json.load(open(HERE + "/lake_mats.json")).items() if not k.startswith("_")}
    for slot, d in GENMAN.get("slots", {}).items():
        defs["MI_" + slot] = {"tex": d.get("tex"), "tint": d.get("tint", [1, 1, 1]), "uv": d.get("uvScale", 1.0),
                              "rough": d.get("roughness", 0.8), "metal": d.get("metallic", 0.0), "twoSided": d.get("twoSided", False)}
    return defs


M_FLAG = "/Game/Range/Hero/Materials/M_W3_Flag"   # the game's flutter cloth (WPO from MPC_BR_Wind; UV.x 0 at the hoist)
FLAGS = ("blue", "white", "yellow")


def flag_mi(c):
    path = MATS + "/MI_Lake_Flag_" + c
    tp = TEXD + "/Flags/T_Lake_Flag_" + c
    if not eal.does_asset_exist(tp):
        t = unreal.AssetImportTask()
        t.filename = "%s/tex/T_Lake_Flag_%s.png" % (ASSETS_W, c); t.destination_path = TEXD + "/Flags"
        t.destination_name = "T_Lake_Flag_" + c; t.automated = True; t.save = False; t.replace_existing = True
        AT.import_asset_tasks([t])
        save(unreal.load_asset(tp))
    parent = unreal.load_asset(M_FLAG) if eal.does_asset_exist(M_FLAG) else None
    if parent is None:
        L("LAKEP WARN no %s: flags keep the fabric MI" % M_FLAG); return None
    mi = unreal.load_asset(path) if eal.does_asset_exist(path) else \
        AT.create_asset("MI_Lake_Flag_" + c, MATS, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    MEL.set_material_instance_texture_parameter_value(mi, "BaseColorTex", unreal.load_asset(tp))
    MEL.set_material_instance_scalar_parameter_value(mi, "Sock", 0.0)
    MEL.update_material_instance(mi)
    save(mi)
    return mi


if "mats" in STEPS:
    for name, d in all_mat_defs().items():
        make_mi(name, d)
    for c in FLAGS:
        flag_mi(c)
    L("LAKEP mats done")


# ================================================================================================ meshes
def import_glb(src, dest, name):
    t = unreal.AssetImportTask()
    t.filename = src; t.destination_path = dest; t.destination_name = name
    t.automated = True; t.save = False; t.replace_existing = True
    AT.import_asset_tasks([t])
    mesh = None
    for p in t.imported_object_paths:
        o = unreal.load_asset(p.split(".")[0])
        if isinstance(o, unreal.StaticMesh):
            mesh = o
    return mesh, list(t.imported_object_paths)


def mesh_path(name, folder):
    # import_glb(dest = folder/name) -> Interchange writes dest/<name>/StaticMeshes/<name>
    return "%s/%s/%s/StaticMeshes/%s" % (folder, name, name, name)


def setup_mesh(m, coll, nanite=True, mat=None):
    ESL.remove_collisions(m)
    bs = m.get_editor_property("body_setup")
    if coll == "box":
        ESL.add_simple_collisions(m, unreal.ScriptCollisionShapeType.BOX)
    elif coll == "cyl":
        ESL.add_simple_collisions(m, unreal.ScriptCollisionShapeType.NDOP10_Z)
    if bs:
        bs.set_editor_property("collision_trace_flag", unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE if coll == "complex"
                               else unreal.CollisionTraceFlag.CTF_USE_DEFAULT)
    ns = m.get_editor_property("nanite_settings")
    ns.set_editor_property("enabled", nanite)
    m.set_editor_property("nanite_settings", ns)
    if mat is not None:
        m.set_material(0, mat)
    save(m)


def _hash(path):
    return hashlib.md5(open(path, "rb").read()).hexdigest() if os.path.exists(path) else None


if "meshes" in STEPS:
    hp = HERE + "/out/mesh_hashes.json"
    H = json.load(open(hp)) if os.path.exists(hp) else {}
    neutral = unreal.load_asset(MATS + "/MI_Lake_Timber_Raw_Board")
    n_new = 0
    for name, spec in S["meshes"].items():
        src = "%s/arch/%s.glb" % (ASSETS_W, name)
        h = _hash(src)
        if H.get(name) == h and eal.does_asset_exist(mesh_path(name, ARCH)):
            continue
        m, paths = import_glb(src, ARCH + "/" + name, name)
        if m is None:
            unreal.log_error("LAKEP import failed %s" % src); continue
        coll = "complex" if spec["kind"] == "wall" and spec.get("holes") else ("cyl" if spec["kind"] == "cyl" else "box")
        setup_mesh(m, coll, True, neutral)
        H[name] = h; n_new += 1
        if n_new == 1:
            b = m.get_bounding_box()
            L("LAKEP axis check %s size %s bounds %s .. %s" % (name, spec.get("size"), b.min, b.max))
    for name, d in GENMAN.get("meshes", {}).items():
        src = "%s/gen/%s" % (ASSETS_W, d["file"])
        h = _hash(src)
        if H.get(name) == h and eal.does_asset_exist(mesh_path(name, PROPS)):
            continue
        m, paths = import_glb(src, PROPS + "/" + name, name)
        if m is None:
            unreal.log_error("LAKEP import failed %s" % src); continue
        reed = name.startswith("SM_Lake_Reed")
        coll = "none" if (reed or name == "SM_Lake_Flag") else "complex"
        setup_mesh(m, coll, True)
        # slot materials -> the MIs of the same name
        for i, sm in enumerate(m.get_editor_property("static_materials")):
            slot = str(sm.get_editor_property("material_slot_name"))
            mi = unreal.load_asset(MATS + "/MI_" + slot) if eal.does_asset_exist(MATS + "/MI_" + slot) else None
            if mi is None:
                # interchange may suffix slot names; match by prefix
                for k in GENMAN.get("slots", {}):
                    if slot.startswith(k) and eal.does_asset_exist(MATS + "/MI_" + k):
                        mi = unreal.load_asset(MATS + "/MI_" + k)
            if mi is not None:
                m.set_material(i, mi)
            else:
                L("LAKEP WARN %s slot %s has no MI" % (name, slot))
        save(m)
        H[name] = h; n_new += 1
    json.dump(H, open(hp, "w"), indent=0)
    L("LAKEP meshes imported %d" % n_new)


# ================================================================================================ placement
KEEP = ('WorldSettings', 'Brush', 'DefaultPhysicsVolume', 'LevelBounds', 'GameplayDebuggerPlayerManager', 'AbstractNavData')
_mcache = {}


def mload(p):
    if p not in _mcache:
        _mcache[p] = unreal.load_asset(p) if eal.does_asset_exist(p) else None
    return _mcache[p]


def open_level(k):
    path = SUB[k]
    assert unreal.EditorLoadingAndSavingUtils.load_map(path), path
    n = 0
    for a in unreal.GameplayStatics.get_all_actors_of_class(world(), unreal.Actor):
        if a.get_class().get_name() in KEEP:
            continue
        eas.destroy_actor(a); n += 1
    L("LAKEP %s emptied (%d actors)" % (k, n))


def save_level(k):
    for i in range(10):
        if unreal.EditorLoadingAndSavingUtils.save_map(world(), SUB[k]):
            L("LAKEP saved %s" % SUB[k]); return
        time.sleep(5)
    raise RuntimeError("save failed " + SUB[k])


def spawn(mesh, loc, rot, label, folder, mats=None, tags=(), scale=None, coll=True, cast=True, cull=0.0):
    a = eas.spawn_actor_from_class(unreal.StaticMeshActor, V(loc[0] * 100.0, loc[1] * 100.0, loc[2] * 100.0), R(rot[0], rot[1], rot[2]))
    c = a.static_mesh_component
    c.set_static_mesh(mesh)
    if scale:
        a.set_actor_scale3d(V(*scale))
    for i, m in enumerate(mats or []):
        if m is not None:
            c.set_material(i, m)
    if not coll:
        c.set_collision_profile_name("NoCollision")
    c.set_editor_property("cast_shadow", cast)
    if cull > 0:
        c.set_editor_property("ld_max_draw_distance", cull * 100.0)
    a.set_actor_label(label)
    a.set_folder_path(folder)
    a.tags = [TAG] + list(tags)
    return a


def place_actors(level):
    n = 0
    for d in S["actors"]:
        if d["level"] != level:
            continue
        m = mload(mesh_path(d["mesh"], ARCH))
        mi = mload(MATS + "/" + d["mat"])
        if m is None:
            L("LAKEP WARN mesh missing %s" % d["mesh"]); continue
        spawn(m, d["loc"], d["rot"], d["label"], d["folder"], [mi], d.get("tags", []))
        n += 1
    return n


def place_gen(level):
    n = 0; miss = set()
    for d in S["gen"]:
        if d["level"] != level:
            continue
        m = mload(mesh_path(d["mesh"], PROPS))
        if m is None:
            miss.add(d["mesh"]); continue
        reed = d["mesh"].startswith("SM_Lake_Reed")
        mats = [mload(MATS + "/MI_Lake_Flag_" + d["flag"])] if d.get("flag") else None
        a = spawn(m, d["loc"], d["rot"], d["label"], d["folder"], mats, d.get("tags", []), d.get("scale"),
                  coll=d.get("coll", "auto") != "none" and not reed and d["mesh"] != "SM_Lake_Flag")
        if d.get("lod0"):
            a.static_mesh_component.set_editor_property("forced_lod_model", 1)
        n += 1
    if miss:
        L("LAKEP gen meshes not imported yet: %s" % sorted(miss))
    return n


def kit_mod():
    sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/kit")
    import kit
    importlib.reload(kit)
    return kit


if "structures" in STEPS:
    open_level("Structures")
    kit = kit_mod()
    nk = 0
    for k in S["kit"]:
        if k["level"] == "Structures":
            acts = kit.place_building(k["spec"], k["folder"]) or []
            for a in acts:
                a.tags = list(a.tags) + [TAG]
            nk += len(acts)
            info = kit.building_info(k["spec"])
            L("LAKEP kit %s: %d actors, anchors %s" % (k["spec"]["label"], len(acts), json.dumps(info.get("anchors"))[:600]))
    na = place_actors("Structures")
    ng = place_gen("Structures")
    L("LAKEP Structures: kit %d, arch %d, gen %d" % (nk, na, ng))
    save_level("Structures")

if "clutter" in STEPS:
    open_level("Clutter")
    kit = kit_mod()
    nk = 0
    for p in S["kit_props"]:
        a = kit.place_prop(p["name"], p["loc"], p["yaw"], p["folder"])
        if a is not None:
            a.tags = list(a.tags) + [TAG] + list(p.get("tags", []))
            nk += 1
    na = place_actors("Clutter")
    ng = place_gen("Clutter")
    L("LAKEP Clutter: kit props %d, arch %d, gen %d" % (nk, na, ng))
    save_level("Clutter")
L("LAKE_PROPS_DONE")
