# W14 TOWN step 3 (ue-py-gpu): the level skeleton.
#   - the 8 sublevels exist (created empty when missing; existing content kept, except Town_Terrain which is rebuilt)
#   - Town_Terrain: the Vellmont landscape (data/town.r16, 0.5 m, M_BRTerrain_Landscape_Town) + the backdrop hill ring
#   - /Game/Maps/Campaign/Town/Campaign_Town (persistent, rebuilt): sublevels (4 always loaded, light/dress Blueprint-streamed,
#     not initially loaded), the post PlayerStart BRPost_T0 (+ actor tags Bench, BRPost_T0). No lights in the persistent level.
import json, math, sys, unreal
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/town')
import townlib as K
from townlib import T, L, V, R, eal, eas, les

# ------------------------------------------------------------------------------------------- sublevels
for s in K.SUBLEVELS:
    p = K.MAPDIR + '/' + s
    if not eal.does_asset_exist(p):
        K.open_level(s)
        K.save_level(s)

# ------------------------------------------------------------------------------------------- terrain
w = K.open_level('Town_Terrain')
for a in unreal.GameplayStatics.get_all_actors_of_class(w, unreal.Actor):
    if isinstance(a, unreal.LandscapeProxy) or a.actor_has_tag(K.TAG):
        eas.destroy_actor(a)
meta = json.load(open(K.DATA + '/meta.json'))
mi = unreal.load_asset(K.ASSETS + '/Terrain/' + json.load(open(K.HERE + '/terrain_cfg.json'))['landscape_material'])
assert mi, 'run build_assets.py first'
lib = unreal.RangeTerrainEditorLibrary
land = lib.create_landscape_from_raw(w, K.DATA + '/town.r16', meta['size'], 1, 127, V(*meta['location_cm']), V(*meta['scale']),
                                     mi, None, '', 'Landscape_Town')
assert land, 'landscape creation failed'
land.set_folder_path('Terrain')
land.tags = [K.TAG]
land.set_editor_property('lod0_screen_size', 1.5)
land.set_editor_property('lod0_distribution_setting', 2.0)
land.set_editor_property('lod_distribution_setting', 2.5)
L('TOWN landscape up_to_date=%s' % lib.force_landscape_update(land))
L('TOWN landscapes: %s' % unreal.RangeEnv2Library.describe_landscapes(w))
K.save_level('Town_Terrain')

# ------------------------------------------------------------------------------------------- persistent
if eal.does_asset_exist(K.PERSIST):
    unreal.EditorLoadingAndSavingUtils.load_map(K.PERSIST)
else:
    assert les.new_level(K.PERSIST, False)
pw = K.world()
unreal.GameplayStatics.flush_level_streaming(pw)
have = set(lv.get_outermost().get_name().split('/')[-1] for lv in unreal.EditorLevelUtils.get_levels(pw))
for s in K.SUBLEVELS:
    if s in have:
        continue
    cls = unreal.LevelStreamingAlwaysLoaded if s in K.ALWAYS else unreal.LevelStreamingDynamic
    ls = unreal.EditorLevelUtils.add_level_to_world(pw, K.MAPDIR + '/' + s, cls)
    if s not in K.ALWAYS and ls:
        for prop, val in (('initially_loaded', False), ('initially_visible', False)):
            try:
                ls.set_editor_property(prop, val)
            except Exception as ex:
                L('TOWN %s.%s: %s' % (s, prop, ex))
        try:
            unreal.EditorLevelUtils.set_level_visibility(ls.get_loaded_level(), False, False)
        except Exception as ex:
            L('TOWN hide %s: %s' % (s, ex))
    L('TOWN sublevel %s -> %s' % (s, ls))
for a in unreal.GameplayStatics.get_all_actors_of_class(pw, unreal.PlayerStart):
    eas.destroy_actor(a)
les.set_current_level_by_name('Campaign_Town')
for pid, (x, y, z) in T.POSTS.items():
    ps = eas.spawn_actor_from_class(unreal.PlayerStart, K.cm(x, y, K.gz(x, y) + 1.0), R(0, 0, 0))
    ps.set_editor_property('player_start_tag', 'BRPost_' + pid)
    ps.tags = ['Bench', 'BRPost_' + pid] if pid == 'T0' else ['BRPost_' + pid]
    ps.set_actor_label('PlayerStart_' + pid)
    ps.set_folder_path('Posts')
    L('TOWN post %s at %s level %s' % (pid, ps.get_actor_location(), ps.get_level().get_outer().get_name()))
ws = pw.get_world_settings()
try:
    ws.set_editor_property('kill_z', -10000.0)
except Exception as ex:
    L('TOWN kill_z: %s' % ex)
K.save_level('Campaign_Town')
L('TOWN_LEVELS_DONE')
