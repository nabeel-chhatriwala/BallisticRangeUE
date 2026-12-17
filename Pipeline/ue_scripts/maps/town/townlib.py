# W14 TOWN: helpers shared by the UE-side build scripts (import inside ue-py / ue-py-gpu).
import json, math, os, struct, sys, time, unreal
HERE = 'C:/Users/confido_employee/ue_scripts/maps/town'
sys.path.insert(0, HERE)
import town_layout as T

DATA = HERE + '/data'
MAPDIR = '/Game/Maps/Campaign/Town'
PERSIST = MAPDIR + '/Campaign_Town'
SUBLEVELS = ['Town_Terrain', 'Town_Structures', 'Town_Veg', 'Town_Clutter',
             'Town_Light_day', 'Town_Light_night', 'Town_Dress_fair', 'Town_Dress_curfew']
ALWAYS = ['Town_Terrain', 'Town_Structures', 'Town_Veg', 'Town_Clutter']
ASSETS = '/Game/BRMaps/Town'
TAG = 'BRTown'
L = unreal.log
eal = unreal.EditorAssetLibrary
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
V = unreal.Vector
R = unreal.Rotator


def world():
    return ues.get_editor_world()


def open_level(name, create=True):
    """Load a Town sublevel (or the persistent map) as the editor world; create it empty if missing."""
    path = MAPDIR + '/' + name
    if eal.does_asset_exist(path):
        ok = unreal.EditorLoadingAndSavingUtils.load_map(path)
        L('TOWN open %s ok=%s' % (path, ok))
    else:
        assert create, path
        assert les.new_level(path, False), path
        L('TOWN new level %s' % path)
    return world()


def clear(only_tag=True):
    n = 0
    for a in unreal.GameplayStatics.get_all_actors_of_class(world(), unreal.Actor):
        if isinstance(a, (unreal.WorldSettings,)) or a.get_class().get_name() in ('WorldSettings', 'Brush', 'DefaultPhysicsVolume', 'LevelBounds'):
            continue
        if only_tag and not a.actor_has_tag(TAG):
            continue
        eas.destroy_actor(a); n += 1
    L('TOWN cleared %d actors' % n)


def save_level(name):
    path = MAPDIR + '/' + name
    for i in range(20):
        if unreal.EditorLoadingAndSavingUtils.save_map(world(), path):
            L('TOWN saved %s' % path)
            return True
        L('TOWN save retry %d %s' % (i, path)); time.sleep(10)
    L('TOWN SAVE FAILED %s' % path)
    return False


def save_asset(a):
    for i in range(10):
        if eal.save_loaded_asset(a, False):
            return True
        time.sleep(5)
    L('TOWN asset save FAILED %s' % a.get_path_name())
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


def spawn_mesh(mesh, x, y, z, yaw=0.0, label='Mesh', folder='Town', scale=(1, 1, 1), mats=None, collision='BlockAll',
               pitch=0.0, roll=0.0, cast_shadow=True, cull=0.0, tags=()):
    if isinstance(mesh, str):
        mesh = unreal.load_asset(mesh)
    a = eas.spawn_actor_from_class(unreal.StaticMeshActor, cm(x, y, z), R(roll, pitch, yaw))
    c = a.static_mesh_component
    c.set_static_mesh(mesh)
    c.set_world_scale3d(V(*scale))
    if mats:
        for i, m in enumerate(mats):
            if m is not None:
                c.set_material(i, unreal.load_asset(m) if isinstance(m, str) else m)
    c.set_collision_profile_name(collision)
    c.set_editor_property('cast_shadow', cast_shadow)
    if cull > 0:
        c.set_editor_property('ld_max_draw_distance', cull * 100.0)
    return tagged(a, label, folder, tags)


# ---------------------------------------------------------------------------------------------- ground height
_H = None


def gz(x, y):
    """Landscape height (m) at world (x, y) m from data/town.r16 (bilinear), = what the landscape renders."""
    global _H
    if _H is None:
        raw = open(DATA + '/town.r16', 'rb').read()
        _H = struct.unpack('<%dH' % (T.LS_SIZE * T.LS_SIZE), raw)
    fx = (x - T.LS_ORIGIN[0]) / T.LS_QUAD; fy = (y - T.LS_ORIGIN[1]) / T.LS_QUAD
    n = T.LS_SIZE
    fx = min(max(fx, 0.0), n - 1.001); fy = min(max(fy, 0.0), n - 1.001)
    ix, iy = int(fx), int(fy); tx, ty = fx - ix, fy - iy

    def h(i, j):
        return (_H[j * n + i] - 32768.0) * T.LS_ZSCALE / 128.0 / 100.0
    a = h(ix, iy) + (h(ix + 1, iy) - h(ix, iy)) * tx
    b = h(ix, iy + 1) + (h(ix + 1, iy + 1) - h(ix, iy + 1)) * tx
    return a + (b - a) * ty
