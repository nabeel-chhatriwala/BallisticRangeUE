# HC bench renderer (HC_GRADE agent). Run through bench.sh, not directly.
# Renders the fixed bench shots of /Game/Maps/Range_Main with the CORRECT capture (BRLookDevLibrary.capture_view_ex mode 1,
# no double sRGB), the level look = ue_scripts/polish/look_params.json (+ per-variant overrides), and the ABRTimeOfDay preset
# of each shot applied like the game does (presets = look_params["_tod"]["presets"] + per-variant "tod_over").
# Args file: ue_scripts/hillclimb/_args/<id>.json  (path in env-less way: bench.sh writes _args/current.json)
#   {"out": "C:/.../ue_shots/hc_grade", "res": [1920,1080], "frames": 48, "shots": [names] | null,
#    "variants": [{"tag": "x", "params": {"PostProcess_Range.settings": {...}, ...},
#                  "tod_over": {"*": {...}, "Noon": {...}}, "cvars": ["r.X 1"]}]}
# Nothing is saved. Every variant starts from the same state (touched properties are snapshotted / restored).
import copy, json, math, os, sys, time, unreal
L = unreal.log
HC = 'C:/Users/confido_employee/ue_scripts/hillclimb'
POL = 'C:/Users/confido_employee/ue_scripts/polish'
sys.path.insert(0, POL)
import polish_lib as P
V = unreal.Vector
A = json.load(open(globals().get('ARGS', HC + '/_args/current.json')))
BASE = json.load(open(A.get('params_file', POL + '/look_params.json')))

# ---- the 8 standard shots: godot eye, godot target, vertical fov, ToD preset
SHOTS = json.load(open(HC + '/shots.json'))

unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
for c in ['r.TextureStreaming 0'] + A.get('cvars', []):
    unreal.SystemLibrary.execute_console_command(world, c)
unreal.RangeTerrainEditorLibrary.finish_all_compilation()
GRASS = hasattr(unreal, 'RangeVegLibrary') and A.get('grass', True)
if GRASS:
    unreal.SystemLibrary.execute_console_command(world, 'grass.GrassMap.UseRuntimeGeneration 0')
    unreal.RangeVegLibrary.build_grass_maps(world)
    unreal.RangeTerrainEditorLibrary.finish_all_compilation()
    unreal.RangeVegLibrary.build_grass_maps(world)

# ---- assets referenced by params (LUTs etc.) must exist: import from "_assets" if missing (same as apply_look)
for path, src in BASE.get('_assets', {}).items():
    if not unreal.EditorAssetLibrary.does_asset_exist(path):
        L('HCB WARNING asset %s missing (run apply_look / lut tool first)' % path)

# ---- TimeOfDay (look-dev instance, drives sun/sky/fog/PPV like the game)
TOD = eas.spawn_actor_from_class(unreal.BRTimeOfDay, V(0, 0, 600), unreal.Rotator(0, 0, 0))
TOD.set_editor_property('look_dev', True)
TOD.bind_targets()


def preset(name, base_presets, over):
    d = None
    for x in base_presets:
        if x['name'].lower().replace(' ', '') == name.lower().replace(' ', ''):
            d = dict(x)
    if d is None:
        raise RuntimeError('no preset ' + name)
    d.update(over.get('*', {}))
    for k, v in over.items():
        if k.lower().replace(' ', '') == name.lower().replace(' ', ''):
            d.update(v)
    for k, f in over.get('*mul', {}).items():     # multiplicative tweaks of every preset ("*mul": {"sky_light_intensity": 1.3})
        d[k] = [x * f for x in d[k]] if isinstance(d[k], list) else d[k] * f
    p = unreal.BRTodPreset()
    for k, v in d.items():
        p.set_editor_property(k, P._conv(p.get_editor_property(k), v))
    return p


# ---- snapshot / restore of every property a variant touches
SNAP = {}


def snapshot(params):
    for key, props in params.items():
        if key.startswith('_'):
            continue
        label, _, attr = key.partition('.')
        if label == 'SkyAtmo':
            label, attr = 'SkyAtmosphere', 'root'
        a = P.find_actor(world, label)
        if a is None:
            continue
        if attr == 'settings':
            if key not in SNAP:
                SNAP[key] = ('settings', a, a.get_editor_property('settings'))
            continue
        obj = a if not attr else (a.root_component if attr == 'root' else a.get_editor_property(attr))
        for k in props:
            sk = key + '|' + k
            if sk not in SNAP:
                try:
                    SNAP[sk] = ('prop', obj, obj.get_editor_property(k), k)
                except Exception as e:
                    L('HCB snapshot fail %s: %s' % (sk, e))


def restore():
    for sk, v in SNAP.items():
        if v[0] == 'settings':
            v[1].set_editor_property('settings', v[2])
        else:
            try:
                v[1].set_editor_property(v[3], v[2])
            except Exception as e:
                L('HCB restore fail %s: %s' % (sk, e))


def merged(base, over):
    out = {k: (dict(v) if isinstance(v, dict) else v) for k, v in base.items()}
    for k, v in over.items():
        if isinstance(v, dict) and isinstance(out.get(k), dict):
            out[k].update(v)
        else:
            out[k] = v
    return out


BENCH_PPV = {'auto_exposure_speed_up': 40.0, 'auto_exposure_speed_down': 40.0}   # converge in the warm-up frames
W, H = A.get('res', [1920, 1080])
FRAMES = int(A.get('frames', 48))
only = A.get('shots')
OUT = A.get('out', 'C:/Users/confido_employee/ue_shots/hc_grade')
for var in A['variants']:
    tag = var['tag']
    os.makedirs(OUT + '/' + tag, exist_ok=True)
    base = json.load(open(var['params_file'])) if var.get('params_file') else BASE   # e.g. a backup look_params for before/after
    prm = merged(base, var.get('params', {}))
    prm = merged(prm, {'PostProcess_Range.settings': BENCH_PPV})
    snapshot(prm)
    P.apply_params(world, prm)
    for c in var.get('cvars', []):
        unreal.SystemLibrary.execute_console_command(world, c)
    presets = prm.get('_tod', base['_tod'])['presets']
    for name, sh in SHOTS.items():
        if only and name not in only:
            continue
        TOD.apply_preset_values(preset(sh['tod'], presets, var.get('tod_over', {})))
        e = P.g2u(*sh['eye']); t = P.g2u(*sh['tgt'])
        rot = unreal.MathLibrary.make_rot_from_x(t - e)
        hfov = math.degrees(2 * math.atan(math.tan(math.radians(sh['vfov']) / 2) * W / H))
        path = '%s/%s/%s.png' % (OUT, tag, name)
        t0 = time.time()
        if GRASS:
            unreal.RangeVegLibrary.regenerate_grass_around(world, [e], True)
        ok = unreal.BRLookDevLibrary.capture_view_ex(world, e, rot, hfov, W, H, FRAMES, path, 1)
        L('HCB shot %s ok=%s %.1fs' % (path, ok, time.time() - t0))
    for c in var.get('cvars_reset', []):
        unreal.SystemLibrary.execute_console_command(world, c)
    restore()
L('HCB_DONE')
