# W14 ACADEMY: UE-side helpers (paths, levels, assets, actors). Only /Game/Maps/Campaign/Academy/** and /Game/BRMaps/Academy/** are written.
import json, math, os, sys, time
import unreal

HERE = "C:/Users/confido_employee/ue_scripts/maps/academy"
sys.path.insert(0, HERE)
DATA = HERE + "/data"
MAPDIR = "/Game/Maps/Campaign/Academy"
PERSIST = MAPDIR + "/Campaign_Academy"
ASSETS = "/Game/BRMaps/Academy"
SUBLEVELS = ["Academy_Terrain", "Academy_Structures", "Academy_Veg", "Academy_Clutter",
             "Academy_Light_morning", "Academy_Light_midday", "Academy_Light_dusk"]
ALWAYS = ["Academy_Terrain", "Academy_Structures", "Academy_Veg", "Academy_Clutter"]
TAG = "BRAcademy"
L = unreal.log
W = unreal.log_warning
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
V = unreal.Vector
R = unreal.Rotator
M_PBR = "/Game/Range/Materials/M_BR_PBR"
_cache = {}


def owned(path):
    return path.startswith(ASSETS + "/") or path.startswith(MAPDIR + "/")


def world():
    return ues.get_editor_world()


def load(p):
    if p in _cache and _cache[p] is not None:
        return _cache[p]
    a = eal.load_asset(p) if eal.does_asset_exist(p.split(".")[0]) else None
    _cache[p] = a
    return a


def save_asset(a, tries=20, wait=10.0):
    p = a.get_path_name()
    assert owned(p), "ACADEMY may not save outside its folders: %s" % p
    for i in range(tries):
        if eal.save_loaded_asset(a, False):
            return True
        L("ACA save retry %d %s" % (i, p)); time.sleep(wait)
    W("ACA SAVE FAILED %s" % p)
    return False


def open_level(name, create=True, fresh=False):
    """Load an Academy level as the editor world (create it empty if missing; fresh = delete + recreate)."""
    path = MAPDIR + "/" + name
    assert owned(path)
    if fresh and eal.does_asset_exist(path):
        eal.delete_asset(path)
    if eal.does_asset_exist(path):
        ok = unreal.EditorLoadingAndSavingUtils.load_map(path)
        L("ACA open %s ok=%s" % (path, ok))
    else:
        assert create, path
        assert les.new_level(path, False), path
        L("ACA new level %s" % path)
    wp = world().get_path_name().split(".")[0]
    assert wp == path, "ACA open_level: editor world is %s, not %s" % (wp, path)
    return world()


def clear(folder_prefix=None, only_tag=True):
    n = 0
    for a in unreal.GameplayStatics.get_all_actors_of_class(world(), unreal.Actor):
        if a.get_class().get_name() in ("WorldSettings", "Brush", "DefaultPhysicsVolume", "LevelBounds"):
            continue
        if only_tag and not a.actor_has_tag(TAG):
            continue
        if folder_prefix and not str(a.get_folder_path()).startswith(folder_prefix):
            continue
        eas.destroy_actor(a); n += 1
    L("ACA cleared %d actors (%s)" % (n, folder_prefix))


def save_level(name):
    path = MAPDIR + "/" + name
    wp = world().get_path_name().split(".")[0]
    assert wp == path, "ACA save_level: editor world is %s, not %s" % (wp, path)
    for i in range(20):
        if unreal.EditorLoadingAndSavingUtils.save_map(world(), path):
            L("ACA saved %s" % path)
            return True
        L("ACA save retry %d %s" % (i, path)); time.sleep(10)
    W("ACA SAVE FAILED %s" % path)
    return False


def cm(x, y, z=0.0):
    return V(x * 100.0, y * 100.0, z * 100.0)


def tagged(a, label, folder, extra_tags=()):
    a.set_actor_label(label)
    a.set_folder_path(folder)
    tags = list(a.tags) if a.tags else []
    for t in (TAG,) + tuple(extra_tags):
        if t not in tags:
            tags.append(t)
    a.tags = tags
    return a


def spawn_mesh(mesh, x, y, z, yaw=0.0, label="Mesh", folder="Academy", scale=(1, 1, 1), mats=None, collision="BlockAll",
               pitch=0.0, roll=0.0, cast_shadow=True, cull=0.0, tags=(), mobility=None):
    if isinstance(mesh, str):
        mesh = load(mesh)
    assert mesh is not None, label
    a = eas.spawn_actor_from_class(unreal.StaticMeshActor, cm(x, y, z), R(roll, pitch, yaw))
    c = a.static_mesh_component
    c.set_static_mesh(mesh)
    c.set_world_scale3d(V(*scale) if not isinstance(scale, (int, float)) else V(scale, scale, scale))
    if mats:
        for i, m in enumerate(mats):
            if m is not None:
                c.set_material(i, load(m) if isinstance(m, str) else m)
    c.set_collision_profile_name(collision)
    c.set_editor_property("cast_shadow", cast_shadow)
    if cull > 0:
        c.set_editor_property("ld_max_draw_distance", cull * 100.0)
    return tagged(a, label, folder, tags)


def part(name):
    """an Academy part mesh (blender/parts.py -> ue/build_parts.py)"""
    m = load("%s/Meshes/%s/%s/StaticMeshes/%s" % (ASSETS, name, name, name))
    assert m is not None, "part %s missing (run build_parts.py)" % name
    return m


def import_file(src, dest, name, save=False):
    t = unreal.AssetImportTask()
    t.filename = src; t.destination_path = dest; t.destination_name = name
    t.automated = True; t.save = save; t.replace_existing = True
    AT.import_asset_tasks([t])
    return [p.split(".")[0] for p in t.imported_object_paths]


def import_tex(src, dest, name, srgb=True, data=False, normal=False, masks=False):
    import_file(src, dest, name)
    tx = eal.load_asset(dest + "/" + name)
    assert tx, src
    tx.set_editor_property("srgb", bool(srgb and not data and not normal and not masks))
    if data:
        tx.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
        tx.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
        tx.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
        tx.set_editor_property("never_stream", True)
    elif normal:
        tx.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
    elif masks:
        tx.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    tx.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
    save_asset(tx)
    return tx


def new_asset(name, folder, cls, factory):
    path = folder + "/" + name
    a = load(path)
    if a is None:
        a = AT.create_asset(name, folder, cls, factory)
        _cache[path] = a
    return a


def make_mi(name, parent, folder, scalars=None, vectors=None, textures=None, statics=None):
    mi = new_asset(name, folder, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    par = load(parent) if isinstance(parent, str) else parent
    assert par is not None, parent
    MEL.set_material_instance_parent(mi, par)
    for k, v in (scalars or {}).items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
    for k, v in (vectors or {}).items():
        v = list(v) + [1.0] * (4 - len(v))
        MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(*v))
    for k, v in (textures or {}).items():
        t = load(v) if isinstance(v, str) else v
        if t is not None:
            MEL.set_material_instance_texture_parameter_value(mi, k, t)
        else:
            W("ACA MI %s: texture %s missing" % (name, v))
    for k, v in (statics or {}).items():
        MEL.set_material_instance_static_switch_parameter_value(mi, k, bool(v))
    MEL.update_material_instance(mi)
    save_asset(mi)
    return mi


def placements():
    return json.load(open(DATA + "/placements.json"))


_H = {}


def _grid(which):
    if which not in _H:
        import array, layout as LY
        meta = json.load(open(DATA + "/meta.json"))[which]
        a = array.array("H"); a.frombytes(open(DATA + "/" + meta["file"], "rb").read())
        _H[which] = (a, meta["size"], meta["location_cm"], meta["scale"])
    return _H[which]


def _tri(which, x, y):
    a, n, loc, sc = _grid(which)
    q = sc[0] / 100.0
    c = (x - loc[0] / 100.0) / q; r = (y - loc[1] / 100.0) / q
    c0 = min(max(int(math.floor(c)), 0), n - 2); r0 = min(max(int(math.floor(r)), 0), n - 2)
    u = min(max(c - c0, 0.0), 1.0); v = min(max(r - r0, 0.0), 1.0)
    def h(rr, cc):
        return ((a[rr * n + cc] - 32768.0) * sc[2] / 128.0 + loc[2]) / 100.0
    h00, h01, h10, h11 = h(r0, c0), h(r0, c0 + 1), h(r0 + 1, c0), h(r0 + 1, c0 + 1)
    if u >= v:
        return h00 + (h01 - h00) * u + (h11 - h01) * v
    return h00 + (h10 - h00) * v + (h11 - h10) * u


def gz(x, y):
    """exact landscape ground (m) at world x, y (near landscape inside its rect, else far)"""
    a, n, loc, sc = _grid("near")
    x0 = loc[0] / 100.0; y0 = loc[1] / 100.0; span = (n - 1) * sc[0] / 100.0
    if x0 < x < x0 + span and y0 < y < y0 + span:
        return _tri("near", x, y)
    return _tri("far", x, y)
