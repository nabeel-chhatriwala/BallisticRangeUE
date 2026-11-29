# GPU cost of render configs: offscreen captures of Range_Main + ProfileGPU dumps.   ue-py-gpu perf.py
#   config ue_scripts/polish/perf_cfg.json {"views": ["standing"], "res": [1920,1080], "configs": [{"tag": "epic", "cvars": [...]}, ...]}
import json, math, sys, unreal
HERE = 'C:/Users/confido_employee/ue_scripts/polish'
sys.path.insert(0, HERE)
import polish_lib as P
L = unreal.log
lib = unreal.RangeTerrainEditorLibrary
cfg = json.load(open(HERE + '/perf_cfg.json'))
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
ex = lambda c: unreal.SystemLibrary.execute_console_command(world, c)
ex('r.TextureStreaming 0')
W, H = cfg.get('res', [1920, 1080])
for c in cfg['configs']:
    for cv in c['cvars']:
        ex(cv)
    for name in cfg.get('views', ['standing']):
        eye_g, tgt_g, vfov = P.VIEWS[name]
        e = P.g2u(*eye_g); t = P.g2u(*tgt_g)
        rot = unreal.MathLibrary.make_rot_from_x(t - e)
        hfov = math.degrees(2 * math.atan(math.tan(math.radians(vfov) / 2) * W / H))
        lib.capture_view(world, e, rot, hfov, W, H, 40, 'C:/Users/confido_employee/ue_shots/polish/perf_%s_%s.png' % (c['tag'], name))
        L('PERFMARK begin %s %s' % (c['tag'], name))
        ex('ProfileGPU')
        lib.capture_view(world, e, rot, hfov, W, H, 3, 'C:/Users/confido_employee/ue_shots/polish/perf_%s_%s_b.png' % (c['tag'], name))
        L('PERFMARK end %s %s' % (c['tag'], name))
L('PERF_DONE')
