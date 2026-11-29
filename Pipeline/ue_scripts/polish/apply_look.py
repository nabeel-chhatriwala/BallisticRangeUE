# Apply ue_scripts/polish/look_params.json to the lighting / post actors of /Game/Maps/Range_Terrain and save it.
#   ue-py apply_look.py      (idempotent; re-run after a terrain `level` rebuild -- build_terrain_level.py does not know these)
# RENDER2 additions (sections of look_params.json, all optional):
#   "_assets": {"/Game/Range/Lighting/T_BR_LensDirt": "C:/.../tex/T_BR_LensDirt.png"}  -> imported if missing
#   "_practicals": [{"label", "loc" [x,y,z cm], "lumens", "temp", "outer", "inner", "atten", "source_radius", "shadows"}]
#        -> warm downward SpotLights (Movable, tag BR_Practical, folder Lighting/Practicals); ABRTimeOfDay scales them per preset
#   "_tod": {"start": 4, "presets": [{field: value}...]}  -> ABRTimeOfDay actor "TimeOfDay" (only if the C++ class exists,
#        i.e. after the module with Source/BallisticRangeUE/Lighting is built; otherwise skipped: the game auto-spawns one)
import json, sys, unreal
HERE = 'C:/Users/confido_employee/ue_scripts/polish'
sys.path.insert(0, HERE)
import polish_lib as P
L = unreal.log
params = json.load(open(HERE + '/look_params.json'))

# ---- assets first (the PPV references them)
for path, src in params.get('_assets', {}).items():
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        continue
    t = unreal.AssetImportTask()
    t.filename = src
    t.destination_path = path.rsplit('/', 1)[0]
    t.destination_name = path.rsplit('/', 1)[1]
    t.automated = True; t.save = True; t.replace_existing = True
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([t])
    a = unreal.load_asset(path)
    if a:
        a.set_editor_property('srgb', True)
        a.set_editor_property('lod_group', unreal.TextureGroup.TEXTUREGROUP_EFFECTS)
        unreal.EditorAssetLibrary.save_loaded_asset(a)
    L('POLISH imported %s ok=%s' % (path, a is not None))

unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Terrain')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
P.apply_params(world, params)
sun = P.find_actor(world, 'Sun')
sun.set_actor_rotation(P.solar_rot(params.get('_tod', {}).get('hours', 19.0)), False)


def place_practicals(lights):
    keep = set()
    for d in lights:
        a = P.find_actor(world, d['label'])
        loc = unreal.Vector(*d['loc'])
        if a is None:
            a = eas.spawn_actor_from_class(unreal.SpotLight, loc, unreal.Rotator(0, -90, 0))
            a.set_actor_label(d['label'])
        a.set_actor_location(loc, False, False)
        a.set_actor_rotation(unreal.Rotator(0, -90, 0), False)   # roll, pitch, yaw: straight down
        a.set_folder_path('Lighting/Practicals')
        a.tags = ['BR_Practical']
        c = a.get_component_by_class(unreal.SpotLightComponent)
        c.set_mobility(unreal.ComponentMobility.MOVABLE)
        c.set_editor_property('intensity_units', unreal.LightUnits.LUMENS)
        c.set_editor_property('intensity', d.get('lumens', 3000.0))
        c.set_editor_property('use_temperature', True)
        c.set_editor_property('temperature', d.get('temp', 2900.0))
        c.set_editor_property('outer_cone_angle', d.get('outer', 70.0))
        c.set_editor_property('inner_cone_angle', d.get('inner', 30.0))
        c.set_editor_property('attenuation_radius', d.get('atten', 900.0))
        c.set_editor_property('source_radius', d.get('source_radius', 12.0))
        c.set_editor_property('soft_source_radius', d.get('soft_source_radius', 0.0))
        c.set_editor_property('cast_shadows', d.get('shadows', True))
        c.set_editor_property('volumetric_scattering_intensity', d.get('volumetric', 0.5))
        c.set_editor_property('specular_scale', d.get('specular', 1.0))
        keep.add(d['label'])
    for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SpotLight):
        if 'BR_Practical' in [str(t) for t in a.tags] and a.get_actor_label() not in keep:
            eas.destroy_actor(a)
    L('POLISH practicals %d' % len(keep))


place_practicals(params.get('_practicals', []))

tod = params.get('_tod')
if tod is not None and hasattr(unreal, 'BRTimeOfDay'):
    a = P.find_actor(world, 'TimeOfDay')
    if a is None:
        a = eas.spawn_actor_from_class(unreal.BRTimeOfDay, unreal.Vector(0, 0, 600), unreal.Rotator(0, 0, 0))
        a.set_actor_label('TimeOfDay')
    a.set_folder_path('Lighting')
    if 'presets' in tod:
        defaults = unreal.BRTimeOfDay.default_presets() if hasattr(unreal.BRTimeOfDay, 'default_presets') else None
        presets = []
        for d in tod['presets']:
            p = unreal.BRTodPreset()
            for k, v in d.items():
                p.set_editor_property(k, P._conv(p.get_editor_property(k), v))
            presets.append(p)
        a.set_editor_property('presets', presets)
    a.set_editor_property('start_preset', tod.get('start', 4))
    L('POLISH TimeOfDay actor placed (%d presets)' % len(a.get_editor_property('presets')))
elif tod is not None:
    L('POLISH TimeOfDay class not in this build -> skipped (the game auto-spawns ABRTimeOfDay once the module is rebuilt)')

for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    a.modify()
les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
ok = les.save_current_level()
L('POLISH apply_look saved=%s' % ok)
