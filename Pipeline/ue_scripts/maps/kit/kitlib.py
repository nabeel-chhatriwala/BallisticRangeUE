# W14 KIT: UE-side helpers (assets, materials, actors). Imported by kit.py and the KIT build scripts.
import json, math, os, time
import unreal

L = unreal.log
W = unreal.log_warning
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
HERE = "C:/Users/confido_employee/ue_scripts/maps/kit"
ROOT = "/Game/BRMaps"
KIT = ROOT + "/Kit"
MATS = ROOT + "/Materials"
PROPS = ROOT + "/Props"
V = unreal.Vector
_cache = {}


def load(p):
    if p in _cache and _cache[p] is not None:
        return _cache[p]
    a = eal.load_asset(p) if eal.does_asset_exist(p) else None
    _cache[p] = a
    return a


def owned(path):
    return path.startswith(KIT + "/") or path.startswith(MATS + "/") or path.startswith(PROPS + "/")


def save(a, tries=20, wait=10.0):
    p = a.get_path_name()
    assert owned(p) or p.startswith("/Game/BRMaps/Kit"), "KIT may not save outside its folders: %s" % p
    for i in range(tries):
        if eal.save_loaded_asset(a, False):
            return True
        L("KIT save retry %d %s" % (i, p)); time.sleep(wait)
    W("KIT SAVE FAILED %s" % p)
    return False


def srgb_hex(h):
    h = h.lstrip("#")
    c = [int(h[i:i + 2], 16) / 255.0 for i in (0, 2, 4)]
    return [x / 12.92 if x <= 0.04045 else ((x + 0.055) / 1.055) ** 2.4 for x in c]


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
    for k, v in (statics or {}).items():
        MEL.set_material_instance_static_switch_parameter_value(mi, k, bool(v))
    MEL.update_material_instance(mi)
    save(mi)
    return mi


def world_xf(origin_m, yaw, p_local, ex, ez):
    """building-local point (m) + axes -> (unreal.Vector cm, unreal.Rotator)"""
    c, s = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
    def rv(v):
        return (c * v[0] - s * v[1], s * v[0] + c * v[1], v[2])
    wp = rv(p_local)
    loc = V((origin_m[0] + wp[0]) * 100.0, (origin_m[1] + wp[1]) * 100.0, (origin_m[2] + wp[2]) * 100.0)
    x = rv(ex); z = rv(ez)
    rot = unreal.MathLibrary.make_rot_from_xz(V(*x), V(*z))
    return loc, rot


def actor_sub():
    return unreal.get_editor_subsystem(unreal.EditorActorSubsystem)


def spawn_mesh(mesh, loc, rot, scale=(1, 1, 1), label=None, folder=None, tags=None, mats=None):
    a = actor_sub().spawn_actor_from_class(unreal.StaticMeshActor, loc, rot)
    if a is None:
        W("KIT spawn failed %s" % mesh.get_path_name()); return None
    a.static_mesh_component.set_static_mesh(mesh)
    a.set_actor_scale3d(V(*scale))
    if label:
        a.set_actor_label(label)
    if folder:
        a.set_folder_path(folder)
    if tags:
        a.tags = [unreal.Name(t) for t in tags]
    smc = a.static_mesh_component
    smc.set_mobility(unreal.ComponentMobility.STATIC)
    if mats:
        for i, m in enumerate(mats):
            if m is not None:
                smc.set_material(i, m)
    return a


def actors_in_folder(folder):
    out = []
    f = str(folder)
    for a in actor_sub().get_all_level_actors():
        p = str(a.get_folder_path())
        if p == f or p.startswith(f + "/"):
            out.append(a)
    return out
