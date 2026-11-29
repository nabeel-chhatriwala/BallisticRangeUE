# Step 2 of the UE terrain port: /Game/Maps/Range_Terrain (landscapes, berms, sky / sun / fog / post) and the persistent
# /Game/Maps/Range_Main that streams it.   ue-py-gpu build_terrain_level.py   (after build_terrain_assets.py)
import json, math, unreal

HERE = 'C:/Users/confido_employee/ue_scripts/terrain'
DATA = HERE + '/data'
TERRAIN_MAP = '/Game/Maps/Range_Terrain'
MAIN_MAP = '/Game/Maps/Range_Main'
log = unreal.log
eal = unreal.EditorAssetLibrary
les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
lib = unreal.RangeTerrainEditorLibrary
meta = json.load(open(DATA + '/meta.json'))
V = unreal.Vector
R = unreal.Rotator

TIME_OF_DAY = 19.0          # Godot default (UiStyle DEFAULT_SETTINGS time_of_day): golden hour


def solar_position(hours, lat_deg=45.0, decl_deg=18.0):
    """RangeWorld.solar_position: (elevation, azimuth) radians; godot sun dir = (sin az cos el, sin el, -cos az cos el)"""
    lat = math.radians(lat_deg); dec = math.radians(decl_deg)
    H = math.radians(15.0 * (hours - 1.0 - 12.0))
    sel = math.sin(lat) * math.sin(dec) + math.cos(lat) * math.cos(dec) * math.cos(H)
    el = math.asin(max(-1.0, min(1.0, sel)))
    az = math.atan2(-math.sin(H) * math.cos(dec), (math.sin(dec) - sel * math.sin(lat)) / math.cos(lat))
    return el, az


for p in (TERRAIN_MAP, MAIN_MAP):
    if eal.does_asset_exist(p):
        eal.delete_asset(p)

# ================================================================ Range_Terrain
assert les.new_level(TERRAIN_MAP, False)
world = ues.get_editor_world()
log('TERRAIN world %s' % world.get_path_name())


def label(a, name, folder):
    a.set_actor_label(name)
    a.set_folder_path(folder)
    return a


m_main = unreal.load_asset('/Game/Range/Materials/M_RangeLandscape')
m_hole = unreal.load_asset('/Game/Range/Materials/M_RangeLandscape_Hole')
mi_berm = unreal.load_asset('/Game/Range/Materials/MI_RangeBerm')

mm = meta['main']
L_main = lib.create_landscape_from_raw(world, DATA + '/' + mm['file'], mm['size'], mm['sections'], mm['quads'],
                                       V(*mm['location_cm']), V(*mm['scale']), m_main, m_hole, DATA + '/' + mm['holes'], 'Landscape_Range')
nm = meta['near']
L_near = lib.create_landscape_from_raw(world, DATA + '/' + nm['file'], nm['size'], nm['sections'], nm['quads'],
                                       V(*nm['location_cm']), V(*nm['scale']), m_main, None, '', 'Landscape_RangeNear')
assert L_main and L_near
for L in (L_main, L_near):
    L.set_folder_path('Terrain')
# the near (0.25 m) landscape keeps its full detail further out; it is small (64 components)
L_near.set_editor_property('lod0_screen_size', 2.0)
L_near.set_editor_property('lod0_distribution_setting', 3.0)
L_near.set_editor_property('lod_distribution_setting', 3.0)
for L in (L_main, L_near):
    log('TERRAIN landscape %s up_to_date=%s' % (L.get_actor_label(), lib.force_landscape_update(L)))

# berms: terrain.glb chunks B_0..B_5 were imported with UE (X, Y) = godot (x, z) -> yaw +90 gives (X, Y) = (-z, x)
for i in range(6):
    sm = unreal.load_asset('/Game/Imported/Range/Terrain/terrain/StaticMeshes/B_%d' % i)
    a = eas.spawn_actor_from_class(unreal.StaticMeshActor, V(0, 0, 0), R(0, 0, 90))
    c = a.static_mesh_component
    c.set_static_mesh(sm)
    c.set_material(0, mi_berm)
    c.set_collision_profile_name('BlockAll')
    label(a, 'Berm_%d' % i, 'Terrain/Berms')
    # collision from the render mesh (the berms are concave)
    body = sm.get_editor_property('body_setup')
    if body:
        body.set_editor_property('collision_trace_flag', unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
        eal.save_loaded_asset(sm, False)

# ---------------------------------------------------------------- sky / sun / atmosphere / fog / post
el, az = solar_position(TIME_OF_DAY)
gd = (math.sin(az) * math.cos(el), math.sin(el), -math.cos(az) * math.cos(el))   # godot, towards the sun
ue_to_sun = (-gd[2], gd[0], gd[1])
fwd = tuple(-c for c in ue_to_sun)                                                 # light travels away from the sun
pitch = math.degrees(math.asin(fwd[2])); yaw = math.degrees(math.atan2(fwd[1], fwd[0]))
log('TERRAIN sun el=%.2f deg az=%.2f deg -> rot pitch=%.2f yaw=%.2f' % (math.degrees(el), math.degrees(az), pitch, yaw))

sun = label(eas.spawn_actor_from_class(unreal.DirectionalLight, V(0, 0, 1000), R(0, pitch, yaw)), 'Sun', 'Lighting')
sc = sun.light_component
sc.set_mobility(unreal.ComponentMobility.MOVABLE)
sc.set_editor_property('intensity', 100000.0)          # lux at the top of the atmosphere; SkyAtmosphere applies transmittance
sc.set_editor_property('atmosphere_sun_light', True)
sc.set_editor_property('cast_shadows', True)
sc.set_editor_property('cast_cloud_shadows', True)
sc.set_editor_property('light_source_angle', 0.5357)
sc.set_editor_property('dynamic_shadow_distance_movable_light', 40000.0)

atmo = label(eas.spawn_actor_from_class(unreal.SkyAtmosphere, V(0, 0, 0), R(0, 0, 0)), 'SkyAtmosphere', 'Lighting')
ac = atmo.get_component_by_class(unreal.SkyAtmosphereComponent)
ac.set_editor_property('transform_mode', unreal.SkyAtmosphereTransformMode.PLANET_TOP_AT_ABSOLUTE_WORLD_ORIGIN)
ac.set_editor_property('aerial_pespective_view_distance_scale', 1.0)
# summer haze: a bit more Mie than the default clear sky (Godot golden hour reads hazy-warm)
ac.set_editor_property('mie_scattering_scale', 0.006)

sky = label(eas.spawn_actor_from_class(unreal.SkyLight, V(0, 0, 500), R(0, 0, 0)), 'SkyLight', 'Lighting')
skc = sky.light_component
skc.set_mobility(unreal.ComponentMobility.MOVABLE)
skc.set_editor_property('real_time_capture', True)
skc.set_editor_property('source_type', unreal.SkyLightSourceType.SLS_CAPTURED_SCENE)
skc.set_editor_property('intensity', 1.0)
skc.set_editor_property('lower_hemisphere_is_black', False)
skc.set_editor_property('lower_hemisphere_color', unreal.LinearColor(0.06, 0.07, 0.04, 1.0))

cloud = label(eas.spawn_actor_from_class(unreal.VolumetricCloud, V(0, 0, 0), R(0, 0, 0)), 'VolumetricCloud', 'Lighting')

fog = label(eas.spawn_actor_from_class(unreal.ExponentialHeightFog, V(0, 0, 0), R(0, 0, 0)), 'HeightFog', 'Lighting')
fc = fog.component
fc.set_editor_property('fog_density', 0.0015)
fc.set_editor_property('fog_height_falloff', 0.08)
fc.set_editor_property('start_distance', 200.0)
fc.set_editor_property('enable_volumetric_fog', True)
fc.set_editor_property('volumetric_fog_scattering_distribution', 0.6)
fc.set_editor_property('volumetric_fog_extinction_scale', 0.5)

ppv = label(eas.spawn_actor_from_class(unreal.PostProcessVolume, V(0, 0, 0), R(0, 0, 0)), 'PostProcess_Range', 'Lighting')
ppv.set_editor_property('unbound', True)
ppv.set_editor_property('priority', 0.0)
s = ppv.get_editor_property('settings')


def ov(name, value):
    s.set_editor_property('override_' + name, True)
    s.set_editor_property(name, value)


ov('dynamic_global_illumination_method', unreal.DynamicGlobalIlluminationMethod.LUMEN)
ov('reflection_method', unreal.ReflectionMethod.LUMEN)
ov('lumen_final_gather_quality', 1.0)
ov('lumen_scene_detail', 1.0)
ov('lumen_scene_view_distance', 40000.0)
ov('lumen_max_trace_distance', 40000.0)
ov('auto_exposure_method', unreal.AutoExposureMethod.AEM_HISTOGRAM)
ov('auto_exposure_min_brightness', 10.0)       # EV100 (r.DefaultFeature.AutoExposure.ExtendDefaultLuminanceRange=true)
ov('auto_exposure_max_brightness', 15.0)
ov('auto_exposure_bias', -0.7)
ov('auto_exposure_apply_physical_camera_exposure', False)
ov('auto_exposure_speed_up', 3.0)
ov('auto_exposure_speed_down', 1.0)
ov('motion_blur_amount', 0.3)
ppv.set_editor_property('settings', s)

assert les.save_current_level()
log('TERRAIN saved %s' % TERRAIN_MAP)

# ================================================================ Range_Main (persistent)
assert les.new_level(MAIN_MAP, False)
main_world = ues.get_editor_world()
ls = unreal.EditorLevelUtils.add_level_to_world(main_world, TERRAIN_MAP, unreal.LevelStreamingAlwaysLoaded)
log('TERRAIN streaming level %s' % ls)
# add_level_to_world makes the new sublevel current: back to the persistent level before spawning / saving
les.set_current_level_by_name('Range_Main')
log('TERRAIN current level %s' % main_world.get_editor_property('current_level') if hasattr(main_world, 'current_level') else '')
# player start at the bench, facing downrange (+X). Godot eye (0, 1.6, 1.2) -> UE (-120, 0, 160)
ps = eas.spawn_actor_from_class(unreal.PlayerStart, V(-120, 0, 100), R(0, 0, 0))
ps.set_actor_label('PlayerStart_Bench')
log('TERRAIN player start level: %s' % ps.get_outer().get_path_name())
assert les.save_all_dirty_levels()
log('TERRAIN saved %s' % MAIN_MAP)
log('TERRAIN_LEVEL_DONE')
