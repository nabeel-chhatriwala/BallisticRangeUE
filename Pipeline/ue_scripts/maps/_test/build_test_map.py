# W14 CORE test map (ue-py-gpu build_test_map.py): /Game/Maps/Campaign/_Test/Campaign_Test, rebuilt from scratch every run.
#   _Test_Terrain      (always loaded)  flat 126 x 126 m landscape, 0.5 m quads, M_BRTerrain_Landscape (diggable), 3 blocks
#   _Test_Light_day    (Blueprint, not initially loaded)  sun + sky + atmosphere + fog + unbound post (Range-like exposure)
#   _Test_Light_night  (Blueprint, not initially loaded)  moon + dim sky + fog + night exposure + one BR_Practical lamp
#   _Test_Dress_a      (Blueprint, not initially loaded)  a red banner + two yellow posts 8-12 m in front of post A
#   Campaign_Test      persistent: the sublevels, PlayerStart BRPost_A at (0, 0) [actor tags Bench, BRPost_A], BRPost_B at
#                      (30, 20) m; no lights. Profile: Config/BRData/Maps/Campaign_Test.json (CORE).
# Only /Game/Maps/Campaign/_Test/** is written.
import os, struct, time, unreal

HERE = 'C:/Users/confido_employee/ue_scripts/maps/_test'
MAPDIR = '/Game/Maps/Campaign/_Test'
PERSIST = MAPDIR + '/Campaign_Test'
SUBS = ['_Test_Terrain', '_Test_Light_day', '_Test_Light_night', '_Test_Dress_a']
ALWAYS = ['_Test_Terrain']
L = unreal.log
eal = unreal.EditorAssetLibrary
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
V = unreal.Vector
R = unreal.Rotator
CUBE = unreal.load_asset('/Engine/BasicShapes/Cube')
CYL = unreal.load_asset('/Engine/BasicShapes/Cylinder')


def world():
    return ues.get_editor_world()


def save(path):
    for i in range(10):
        if unreal.EditorLoadingAndSavingUtils.save_map(world(), path):
            L('CTEST saved %s' % path)
            return
        L('CTEST save retry %d %s' % (i, path)); time.sleep(5)
    raise RuntimeError('save failed ' + path)


KEEP_CLASSES = ('WorldSettings', 'Brush', 'DefaultPhysicsVolume', 'LevelBounds', 'GameplayDebuggerPlayerManager', 'AbstractNavData')


def fresh(path, delete=False):
    """An empty level at path: a new one, or the existing one emptied (sublevels: deleting a referenced, loaded world
    leaves its package behind and new_level then refuses the path)."""
    if eal.does_asset_exist(path) and delete:
        eal.delete_asset(path)
        unreal.SystemLibrary.collect_garbage()
    if eal.does_asset_exist(path):
        assert unreal.EditorLoadingAndSavingUtils.load_map(path), path
        n = 0
        for a in unreal.GameplayStatics.get_all_actors_of_class(world(), unreal.Actor):
            if a.get_class().get_name() in KEEP_CLASSES:
                continue
            eas.destroy_actor(a); n += 1
        L('CTEST emptied %s (%d actors)' % (path, n))
    else:
        assert les.new_level(path, False), path
    return world()


def lab(a, label, folder, mat=None):
    a.set_actor_label(label)
    a.set_folder_path(folder)
    a.tags = ['BRCoreTest'] + (['BRMat=' + mat] if mat else [])
    return a


def block(label, mesh, x, y, z, sx, sy, sz, yaw=0.0, mat='concrete'):
    a = eas.spawn_actor_from_class(unreal.StaticMeshActor, V(x * 100, y * 100, z * 100), R(0, 0, yaw))
    c = a.static_mesh_component
    c.set_static_mesh(mesh)
    c.set_world_scale3d(V(sx, sy, sz))
    c.set_collision_profile_name('BlockAll')
    return lab(a, label, 'CoreTest', mat)


# ---------------------------------------------------------------------------------------------- data: flat heightmap
N = 4 * 63 + 1   # 4 x 4 components of 63 quads (1 section) = 253 verts per side
raw = HERE + '/data/flat.r16'
with open(raw, 'wb') as f:
    f.write(struct.pack('<%dH' % (N * N), *([32768] * (N * N))))
L('CTEST heightmap %s %d x %d' % (raw, N, N))

# ---------------------------------------------------------------------------------------------- _Test_Terrain
w = fresh(MAPDIR + '/_Test_Terrain')
mland = unreal.load_asset('/Game/BRTerrain/M_BRTerrain_Landscape')
mhole = unreal.load_asset('/Game/BRTerrain/M_BRTerrain_LandscapeHole')
assert mland, 'M_BRTerrain_Landscape missing'
lib = unreal.RangeTerrainEditorLibrary
land = lib.create_landscape_from_raw(w, raw, N, 1, 63, V(-3000.0, -6300.0, 0.0), V(50.0, 50.0, 100.0), mland, mhole, '', 'Landscape_CoreTest')
assert land, 'landscape creation failed'
land.set_folder_path('Terrain')
L('CTEST landscape up_to_date=%s' % lib.force_landscape_update(land))
# three blocks to shoot / stand behind (bullets, ground traces, destruction smoke test)
block('Wall', CUBE, 15.0, -5.0, 1.0, 0.3, 4.0, 2.0)
block('Crate', CUBE, 10.0, 4.0, 0.5, 1.0, 1.0, 1.0)
block('Pillar', CYL, 25.0, 8.0, 1.5, 0.6, 0.6, 3.0)
save(MAPDIR + '/_Test_Terrain')

# ---------------------------------------------------------------------------------------------- light presets


def light_level(name, sun_pitch, sun_yaw, sun_lux, sun_color, sky_int, fog_density, fog_color, ev_min, ev_max, ev_bias, lamp):
    fresh(MAPDIR + '/' + name)
    sun = lab(eas.spawn_actor_from_class(unreal.DirectionalLight, V(0, 0, 1000), R(0, sun_pitch, sun_yaw)), 'Sun', 'Lighting')
    sc = sun.light_component
    sc.set_mobility(unreal.ComponentMobility.MOVABLE)
    sc.set_editor_property('intensity', sun_lux)
    sc.set_editor_property('light_color', sun_color)
    sc.set_editor_property('atmosphere_sun_light', True)
    sc.set_editor_property('cast_shadows', True)
    sc.set_editor_property('dynamic_shadow_distance_movable_light', 20000.0)
    lab(eas.spawn_actor_from_class(unreal.SkyAtmosphere, V(0, 0, 0), R(0, 0, 0)), 'SkyAtmosphere', 'Lighting')
    sky = lab(eas.spawn_actor_from_class(unreal.SkyLight, V(0, 0, 500), R(0, 0, 0)), 'SkyLight', 'Lighting')
    skc = sky.light_component
    skc.set_mobility(unreal.ComponentMobility.MOVABLE)
    skc.set_editor_property('real_time_capture', True)
    skc.set_editor_property('source_type', unreal.SkyLightSourceType.SLS_CAPTURED_SCENE)
    skc.set_editor_property('intensity', sky_int)
    fog = lab(eas.spawn_actor_from_class(unreal.ExponentialHeightFog, V(0, 0, 0), R(0, 0, 0)), 'HeightFog', 'Lighting')
    fc = fog.component
    fc.set_editor_property('fog_density', fog_density)
    fc.set_editor_property('fog_inscattering_luminance', fog_color)
    ppv = lab(eas.spawn_actor_from_class(unreal.PostProcessVolume, V(0, 0, 0), R(0, 0, 0)), 'PostProcess', 'Lighting')
    ppv.set_editor_property('unbound', True)
    s = ppv.get_editor_property('settings')
    for k, v in (('auto_exposure_method', unreal.AutoExposureMethod.AEM_HISTOGRAM), ('auto_exposure_min_brightness', ev_min),
                 ('auto_exposure_max_brightness', ev_max), ('auto_exposure_bias', ev_bias),
                 ('auto_exposure_apply_physical_camera_exposure', False)):
        s.set_editor_property('override_' + k, True)
        s.set_editor_property(k, v)
    ppv.set_editor_property('settings', s)
    if lamp:
        pl = lab(eas.spawn_actor_from_class(unreal.PointLight, V(600, 250, 350), R(0, 0, 0)), 'Lamp', 'Lighting')
        plc = pl.light_component
        plc.set_mobility(unreal.ComponentMobility.MOVABLE)
        plc.set_editor_property('intensity_units', unreal.LightUnits.LUMENS)
        plc.set_editor_property('intensity', 300.0)
        plc.set_editor_property('attenuation_radius', 2500.0)
        plc.set_editor_property('light_color', unreal.Color(255, 190, 120, 255))
        pl.tags = ['BRCoreTest', 'BR_Practical']
    save(MAPDIR + '/' + name)


light_level('_Test_Light_day', -42.0, 35.0, 100000.0, unreal.Color(255, 246, 232, 255), 1.0, 0.012,
            unreal.LinearColor(0.45, 0.55, 0.7, 1.0), 10.0, 15.0, -0.5, False)
light_level('_Test_Light_night', -28.0, -120.0, 0.6, unreal.Color(150, 175, 255, 255), 0.6, 0.03,
            unreal.LinearColor(0.01, 0.015, 0.03, 1.0), 1.5, 1.5, 0.0, True)   # fixed night exposure (EV100 1.5)

# ---------------------------------------------------------------------------------------------- dress
fresh(MAPDIR + '/_Test_Dress_a')
block('Banner', CUBE, 9.0, 0.0, 2.2, 0.1, 3.0, 0.9, mat='pine')
block('PoleL', CYL, 9.0, -1.6, 1.25, 0.12, 0.12, 2.5, mat='pine')
block('PoleR', CYL, 9.0, 1.6, 1.25, 0.12, 0.12, 2.5, mat='pine')
save(MAPDIR + '/_Test_Dress_a')

# ---------------------------------------------------------------------------------------------- persistent
# (re-run: the existing persistent level is kept - deleting / re-adding streaming levels of a loaded world asserts -
#  its posts are respawned and missing sublevels added)
if eal.does_asset_exist(PERSIST):
    assert unreal.EditorLoadingAndSavingUtils.load_map(PERSIST), PERSIST
    pw = world()
    for a in unreal.GameplayStatics.get_all_actors_of_class(pw, unreal.PlayerStart):
        eas.destroy_actor(a)
else:
    assert les.new_level(PERSIST, False), PERSIST
    pw = world()
for s in SUBS:
    ls = unreal.GameplayStatics.get_streaming_level(pw, s)
    if not ls:
        cls = unreal.LevelStreamingAlwaysLoaded if s in ALWAYS else unreal.LevelStreamingDynamic
        ls = unreal.EditorLevelUtils.add_level_to_world(pw, MAPDIR + '/' + s, cls)
    assert ls, s
    if s not in ALWAYS:
        for prop in ('initially_loaded', 'initially_visible'):
            try:
                ls.set_editor_property(prop, False)
            except Exception as ex:
                L('CTEST %s.%s: %s' % (s, prop, ex))
    L('CTEST sublevel %s -> %s' % (s, ls.get_class().get_name()))
les.set_current_level_by_name('Campaign_Test')
for pid, x, y, tags in (('A', 0.0, 0.0, ['Bench', 'BRPost_A']), ('B', 30.0, 20.0, ['BRPost_B'])):
    ps = eas.spawn_actor_from_class(unreal.PlayerStart, V(x * 100, y * 100, 100.0), R(0, 0, 0))
    ps.set_editor_property('player_start_tag', 'BRPost_' + pid)
    ps.tags = tags
    ps.set_actor_label('PlayerStart_' + pid)
    ps.set_folder_path('Posts')
    L('CTEST post %s at %s level %s' % (pid, ps.get_actor_location(), ps.get_level().get_outer().get_name()))
try:
    pw.get_world_settings().set_editor_property('kill_z', -10000.0)
except Exception as ex:
    L('CTEST kill_z: %s' % ex)
save(PERSIST)
L('CTEST_DONE')
