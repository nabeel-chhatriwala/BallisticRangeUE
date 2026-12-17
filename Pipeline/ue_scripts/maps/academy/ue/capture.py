# W14 ACADEMY: offscreen editor stills of Campaign_Academy (ue-py-gpu). Args: data/capture_args.json
#   {"shots": [{"light": "midday", "views": ["r0_fwd", ...] | "all"}, ...], "res": [1600, 900], "frames": 64, "tag": "_v1",
#    "out": "C:/Users/confido_employee/ue_shots/w14academy"}
# Views: cfg/capture_views.json (eye / target in world metres; z above the local ground when "rel": true (default); "fov" = vertical).
import json, math, os, sys, unreal
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/academy/ue')
import acalib as K
from acalib import L, V

A = json.load(open(K.DATA + '/capture_args.json'))
VIEWS = json.load(open(K.HERE + '/cfg/capture_views.json'))
OUT = A.get('out', 'C:/Users/confido_employee/ue_shots/w14academy')
os.makedirs(OUT, exist_ok=True)
W, H = A.get('res', [1600, 900])
FR = int(A.get('frames', 64))
unreal.EditorLoadingAndSavingUtils.load_map(K.PERSIST)
w = K.world()
unreal.GameplayStatics.flush_level_streaming(w)
levels = {lv.get_outermost().get_name().split('/')[-1]: lv for lv in unreal.EditorLevelUtils.get_levels(w)}
L('ACACAP levels %s' % sorted(levels))
for shot in A['shots']:
    light = shot['light']
    for nm, lv in levels.items():
        if '_Light_' in nm:
            unreal.EditorLevelUtils.set_level_visibility(lv, nm == 'Academy_Light_' + light, False)
    names = [k for k in VIEWS if not k.startswith('_')] if shot.get('views', 'all') == 'all' else shot['views']
    for n in names:
        v = VIEWS[n]
        e = list(v['eye']); t = list(v['target'])
        if v.get('rel', True):
            e[2] += K.gz(e[0], e[1]); t[2] += K.gz(t[0], t[1])
        d = V((t[0] - e[0]) * 100, (t[1] - e[1]) * 100, (t[2] - e[2]) * 100)
        rot = unreal.MathLibrary.make_rot_from_x(d)
        vfov = v.get('fov', 50.0)
        hfov = math.degrees(2 * math.atan(math.tan(math.radians(vfov) / 2) * W / H))
        path = '%s/%s_%s%s.png' % (OUT, light, n, A.get('tag', ''))
        ok = unreal.BRLookDevLibrary.capture_view_ex(w, K.cm(*e), rot, hfov, W, H, FR, path, 1)
        L('ACACAP %s ok=%s' % (path, ok))
L('ACACAP_DONE')
