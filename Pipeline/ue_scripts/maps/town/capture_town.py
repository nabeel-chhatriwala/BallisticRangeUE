# W14 TOWN: offscreen editor stills of Campaign_Town (ue-py-gpu). Args: data/capture_args.json
#   {"light": "day", "dress": ["fair"], "views": ["t0_memorial", ...] | "all", "res": [1600, 900], "frames": 64, "tag": "_v1",
#    "out": "C:/Users/confido_employee/ue_shots/w14town"}
# Views live in capture_views.json (eye / target in world metres, z above the local ground when "rel": true).
import json, math, os, sys, unreal
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/town')
import townlib as K
from townlib import T, L, V

ARGS = json.load(open(K.DATA + '/capture_args.json'))
if isinstance(ARGS, dict):
    ARGS = [ARGS]
VIEWS = json.load(open(K.HERE + '/capture_views.json'))
unreal.EditorLoadingAndSavingUtils.load_map(K.PERSIST)
w = K.world()
unreal.GameplayStatics.flush_level_streaming(w)
for A in ARGS:
    OUT = A.get('out', 'C:/Users/confido_employee/ue_shots/w14town')
    os.makedirs(OUT, exist_ok=True)
    W, H = A.get('res', [1600, 900])
    FR = int(A.get('frames', 64))
    want = set(['Town_Light_' + A.get('light', 'day')] + ['Town_Dress_' + d for d in A.get('dress', [])])
    for lv in unreal.EditorLevelUtils.get_levels(w):
        nm = lv.get_outermost().get_name().split('/')[-1]
        if nm.startswith('Town_Light_') or nm.startswith('Town_Dress_'):
            vis = nm in want
            unreal.EditorLevelUtils.set_level_visibility(lv, vis, False)
            L('TOWNCAP level %s visible=%s' % (nm, vis))
    # KIT's window interiors / lamp heads: MPC_Kit.NightFactor (runtime value in the editor world only, asset untouched;
    # in game CORE drives it from br.map.Light)
    mpc = unreal.load_asset('/Game/BRMaps/Materials/MPC_Kit')
    lib = getattr(unreal, 'KismetMaterialLibrary', None) or getattr(unreal, 'MaterialLibrary', None)
    if mpc and lib:
        nf = 1.0 if A.get('light', 'day') == 'night' else 0.0
        try:
            lib.set_scalar_parameter_value(w, mpc, 'NightFactor', nf)
            L('TOWNCAP MPC_Kit.NightFactor=%s (%s)' % (nf, lib.__name__))
        except Exception as ex:
            L('TOWNCAP MPC_Kit.NightFactor not set: %s' % ex)
    else:
        L('TOWNCAP MPC_Kit / material library missing: %s %s' % (mpc, lib))
    names = list(VIEWS.keys()) if A.get('views', 'all') == 'all' else A['views']
    for n in names:
        v = VIEWS[n]
        e = list(v['eye']); t = list(v['target'])
        if v.get('rel', True):
            e[2] += K.gz(e[0], e[1]); t[2] += K.gz(t[0], t[1])
        d = unreal.Vector((t[0] - e[0]) * 100, (t[1] - e[1]) * 100, (t[2] - e[2]) * 100)
        rot = unreal.MathLibrary.make_rot_from_x(d)
        vfov = v.get('vfov', 50.0)
        hfov = math.degrees(2 * math.atan(math.tan(math.radians(vfov) / 2) * W / H))
        path = '%s/%s_%s%s.png' % (OUT, A.get('light', 'day'), n, A.get('tag', ''))
        ok = unreal.BRLookDevLibrary.capture_view_ex(w, K.cm(*e), rot, hfov, W, H, FR, path, 1)
        L('TOWNCAP %s ok=%s' % (path, ok))
L('TOWNCAP_DONE')
