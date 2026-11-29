# Step 3: verify collision heights vs the Godot heightmaps and render offscreen stills of /Game/Maps/Range_Main.
#   ue-py-gpu capture_terrain.py        env BR_SHOTS="bench,aerial" BR_TOD="19.0" BR_FRAMES=48 BR_RES=1920x1080
import json, math, os, struct, unreal

HERE = 'C:/Users/confido_employee/ue_scripts/terrain'
OUT = 'C:/Users/confido_employee/ue_shots/terrain'
BR = 'C:/Users/confido_employee/BallisticRange/range/data'
log = unreal.log
lib = unreal.RangeTerrainEditorLibrary
V = unreal.Vector

cfg = {}
if os.path.exists(HERE + '/capture_cfg.json'):
    cfg = json.load(open(HERE + '/capture_cfg.json'))
SHOTS = cfg.get('shots', ['bench', 'standing', 'aerial', 'lawn', 'gravel'])
TODS = cfg.get('tods', [19.0])
FRAMES = int(cfg.get('frames', 48))
W, H = cfg.get('res', [1920, 1080])
VERIFY = cfg.get('verify', True)
TAG = cfg.get('tag', '')

unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
levels = unreal.EditorLevelUtils.get_levels(world)
log('CAPTURE levels=%s' % [l.get_path_name() for l in levels])
if len(levels) < 2:
    unreal.GameplayStatics.flush_level_streaming(world)
    levels = unreal.EditorLevelUtils.get_levels(world)
    log('CAPTURE after flush levels=%s' % [l.get_path_name() for l in levels])
actors = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor)
log('CAPTURE actors=%d' % len(actors))
sun = [a for a in actors if a.get_actor_label() == 'Sun'][0]


def g2u(x, y, z):
    return V(-z * 100.0, x * 100.0, y * 100.0)


# ---------------------------------------------------------------- collision height check (line traces)
def load_maps():
    L = json.load(open(BR + '/layout.json'))
    out = []
    for h in L['heightmaps']:
        raw = open(BR + '/' + h['file'].split('/')[-1], 'rb').read()
        out.append((h, struct.unpack('<%df' % (h['nx'] * h['nz']), raw)))
    return out


def height_at(maps, x, z):
    for h, d in maps:
        sp = h['spacing']; fx = (x - h['x0']) / sp; fz = (z - h['z0']) / sp
        if fx < 0 or fz < 0 or fx >= h['nx'] - 1 or fz >= h['nz'] - 1:
            continue
        ix = int(fx); iz = int(fz); tx = fx - ix; tz = fz - iz; nx = h['nx']
        a = d[iz * nx + ix]; b = d[iz * nx + ix + 1]; c = d[(iz + 1) * nx + ix]; e = d[(iz + 1) * nx + ix + 1]
        return ((a + (b - a) * tx) * (1 - tz) + (c + (e - c) * tx) * tz) * sp
    return None


if VERIFY:
    import random
    maps = load_maps()
    rnd = random.Random(7)
    regions = {'near': (-127, 125, -231, 21), 'fine': (-1000, 1000, -4000, -260), 'coarse': (-4000, 4000, -6000, 1900)}
    for name, (x0, x1, z0, z1) in regions.items():
        errs = []; miss = 0
        for k in range(400):
            x = rnd.uniform(x0, x1); z = rnd.uniform(z0, z1)
            if name == 'coarse' and -1030 < x < 1030 and -4100 < z < 10:
                continue
            ref = height_at(maps, x, z)
            hit = unreal.SystemLibrary.line_trace_single(world, g2u(x, 2000, z), g2u(x, -100, z), unreal.TraceTypeQuery.TRACE_TYPE_QUERY1,
                                                         False, [], unreal.DrawDebugTrace.NONE, True)
            if hit is None:
                miss += 1; continue
            t = hit.to_tuple()
            hp = t[4] if len(t) > 4 else None    # (blocking, initial_overlap, time, distance, location, impact_point, ...)
            comp = t[10] if len(t) > 10 else None
            if comp is not None and 'Landscape' not in comp.get_class().get_name():
                continue   # berm mesh
            errs.append(hp.z / 100.0 - ref)
        if errs:
            errs.sort(key=abs)
            rms = math.sqrt(sum(e * e for e in errs) / len(errs))
            log('CAPTURE heightcheck %s n=%d miss=%d rms=%.4f m p95=%.4f m max=%.4f m' % (
                name, len(errs), miss, rms, abs(errs[int(len(errs) * 0.95) - 1]), abs(errs[-1])))
        else:
            log('CAPTURE heightcheck %s: no hits (miss=%d)' % (name, miss))

# ---------------------------------------------------------------- stills
VIEWS = {   # tests/range_view.gd (godot eye, target, vertical fov)
    'bench': ((0, 1.25, 1.2), (0, 0.9, -200), 55.0),
    'standing': ((0, 1.62, 1.2), (-6, 0.6, -120), 55.0),
    'aerial': ((70, 75, 70), (10, 0, -180), 60.0),
    'lawn': ((2.0, 0.45, -2.2), (5.0, 0.0, -9.0), 60.0),
    'gravel': ((-11.0, 1.6, 0.5), (-12.5, 0.0, -3.5), 60.0),
    'hill': ((0, 1.62, 1.2), (60, 120, -3000), 30.0),
    'far_aerial': ((900, 600, 900), (0, 0, -2000), 60.0),
}


def solar_rot(hours):
    lat = math.radians(45.0); dec = math.radians(18.0)
    Hh = math.radians(15.0 * (hours - 13.0))
    sel = math.sin(lat) * math.sin(dec) + math.cos(lat) * math.cos(dec) * math.cos(Hh)
    el = math.asin(sel)
    az = math.atan2(-math.sin(Hh) * math.cos(dec), (math.sin(dec) - sel * math.sin(lat)) / math.cos(lat))
    el = max(el, math.radians(0.6))
    gd = (math.sin(az) * math.cos(el), math.sin(el), -math.cos(az) * math.cos(el))
    f = (gd[2], -gd[0], -gd[1])
    return unreal.Rotator(0, math.degrees(math.asin(f[2])), math.degrees(math.atan2(f[1], f[0])))


os.makedirs(OUT, exist_ok=True)
for tod in TODS:
    sun.set_actor_rotation(solar_rot(tod), False)
    for name in SHOTS:
        eye, tgt, vfov = VIEWS[name]
        e = g2u(*eye); t = g2u(*tgt)
        d = t - e
        rot = unreal.MathLibrary.make_rot_from_x(d)
        hfov = math.degrees(2 * math.atan(math.tan(math.radians(vfov) / 2) * W / H))
        path = '%s/ue_%s_t%s%s.png' % (OUT, name, ('%.2f' % tod).replace('.', 'p'), TAG)
        ok = lib.capture_view(world, e, rot, hfov, W, H, FRAMES, path)
        log('CAPTURE %s tod=%.2f ok=%s' % (path, tod, ok))
log('CAPTURE_DONE')
