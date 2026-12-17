# W14 TOWN: pure-python building plan for Vellmont (no unreal). Turns town_layout.SEGMENTS / MASSING / town hall /
# station into kit.place_building specs, solves bay counts so every run fills its frontage, and checks the result
# against the AI corridors and the other footprints. Run directly to print the plan:  python3 town_buildings.py
import math, os, random, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(os.path.dirname(HERE), 'kit'))
import town_layout as T
import kit_layout as KL

BAYS = {'A': (2, 5), 'B': (3, 5), 'C': (2, 4), 'D': (2, 5), 'E': (2, 4), 'F': (3, 5)}
TOWN_COLOURS = ['ochre', 'oxide', 'sage', 'greyblue', 'cream', 'salmon', 'white', 'sand']
OVER = 0.35            # a run may end this far past its nominal end (into a street) instead of leaving a gap
TOWNHALL_Z = 0.3       # the town hall stands on a 0.3 m granite podium (two 0.15 m treads up from the square)


def yaw_for_face(face):
    """kit frame: front faces local -y; world normal = Rz(yaw) * (0, -1) = (sin yaw, -cos yaw)"""
    return math.degrees(math.atan2(face[0], -face[1]))


def solve_bays(types, length):
    """bay counts (in type order) whose total width best fills length (<= length + OVER): cost = leftover gap (m) * 1.5
    + 0.6 per bay away from the type's default (keeps houses near their designed proportions)"""
    states = {0.0: (0.0, [])}
    for t in types:
        bw = KL.TYPES[t]['bay_w']
        lo, hi = BAYS[t]
        dflt = KL.TYPES[t]['bays']
        nxt = {}
        for tot, (dev, seq) in states.items():
            for n in range(lo, hi + 1):
                w = round(tot + n * bw, 2)
                d = dev + abs(n - dflt)
                if w <= length + OVER and (w not in nxt or nxt[w][0] > d):
                    nxt[w] = (d, seq + [n])
        states = nxt
    if not states:
        raise ValueError('segment too short for %s (%.1f m)' % (types, length))
    best = min(states, key=lambda w: (max(0.0, length - w) * 1.5 + max(0.0, w - length) * 0.5 + 0.6 * states[w][0]))
    return states[best][1], best


def plan():
    rnd = random.Random(1414)
    specs, fillers = [], []
    last_col = None
    for seg in T.SEGMENTS:
        sx, sy = seg['start']; ex, ey = seg['end']
        L = math.hypot(ex - sx, ey - sy)
        dx, dy = (ex - sx) / L, (ey - sy) / L
        yaw = yaw_for_face(seg['face'])
        # sanity: local +x of that yaw must run start -> end
        lx, ly = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
        assert abs(lx - dx) < 1e-6 and abs(ly - dy) < 1e-6, (seg['name'], yaw, (lx, ly), (dx, dy))
        bays, total = solve_bays(seg['types'], L)
        s = max(0.0, L - total) if seg.get('align') == 'end' else 0.0
        n = len(seg['types'])
        for i, (t, nb) in enumerate(zip(seg['types'], bays)):
            w = nb * KL.TYPES[t]['bay_w']
            col = rnd.choice([c for c in TOWN_COLOURS if c != last_col])
            last_col = col
            st = rnd.randint(*seg['storeys'])
            if t == 'E':
                st = min(st, 3)
            spec = {'type': t, 'bays': nb, 'storeys': st, 'origin': [round(sx + dx * s, 3), round(sy + dy * s, 3), 0.0],
                    'yaw': round(yaw, 3), 'colour': col, 'weathering': rnd.choice([0, 1, 1, 2]), 'roof': seg['roofs'][i],
                    'seed': 100 + len(specs), 'label': 'Town_%s_%02d_%s' % (seg['name'], i, t), 'depth': seg['depth']}
            if t == 'F':
                spec['roof'] = 'flat'
            if seg.get('arcade'):
                spec['arcade'] = True
            else:
                # avenue / lane shops: one or two shopfront bays at street level
                spec['shopfronts'] = sorted(rnd.sample(range(nb), min(nb, rnd.choice([0, 1, 1, 2]))))
            if t == 'D':
                if i == 0 and seg.get('corner_start'):
                    spec['corner'] = 'left'
                elif i == n - 1 and seg.get('corner_end'):
                    spec['corner'] = 'right'
            specs.append(dict(spec, _seg=seg['name'], _width=w))
            s += w
        if total < L - 0.05 and seg.get('closed'):
            gap = L - total
            fillers.append(dict(name='Town_%s_filler' % seg['name'], x=sx + dx * (total + gap / 2), y=sy + dy * (total + gap / 2),
                                yaw=yaw, w=gap, d=seg['depth'] - 1.0, h=9.0, face=seg['face']))
    # civic buildings
    specs.append({'type': 'townhall', 'origin': [-4.0, -8.0, TOWNHALL_Z], 'yaw': 90.0, 'colour': 'cream', 'weathering': 1,
                  'seed': 7, 'label': 'Town_TownHall', '_seg': 'civic', '_width': 44.0})
    specs.append({'type': 'station', 'origin': [230.0, 34.0, 0.0], 'yaw': -90.0, 'colour': 'sand', 'weathering': 1, 'seed': 9,
                  'label': 'Town_Station', '_seg': 'civic', '_width': 40.0, 'depth': 14.0})
    # massing blocks: kit 'massing' type, facade on the block's south side facing -y
    for k, (x0, x1, y0, y1, st) in enumerate(T.MASSING):
        bw = KL.TYPES['massing']['bay_w']
        nb = max(1, int(round((x1 - x0) / bw)))
        specs.append({'type': 'massing', 'bays': nb, 'storeys': st, 'origin': [x0, y0, 0.0], 'yaw': 0.0, 'depth': round(y1 - y0, 2),
                      'colour': TOWN_COLOURS[k % len(TOWN_COLOURS)], 'roof': 'gable' if (y1 - y0) < 26 else 'hip', 'seed': 300 + k,
                      'label': 'Town_Massing_%02d' % k, '_seg': 'massing', '_width': nb * bw})
    return specs, fillers


def footprint(spec):
    b, _ = KL.layout({k: v for k, v in spec.items() if not k.startswith('_')}, warn=lambda m: None)
    x0, y0, x1, y1 = 0.0, 0.0, b.W, b.D          # walls only (roof overhang is above head height)
    o = spec['origin']; yaw = spec['yaw']
    pts = [KL.to_world(o, yaw, (x, y, 0)) for (x, y) in ((x0, y0), (x1, y0), (x1, y1), (x0, y1))]
    return [(p[0], p[1]) for p in pts], b


def poly_seg_dist(poly, a, b):
    """min distance between a convex quad and a segment (0 if they intersect)"""
    def inside(p):
        s = None
        for i in range(4):
            (x0, y0), (x1, y1) = poly[i], poly[(i + 1) % 4]
            c = (x1 - x0) * (p[1] - y0) - (y1 - y0) * (p[0] - x0)
            if abs(c) < 1e-9:
                continue
            if s is None:
                s = c > 0
            elif (c > 0) != s:
                return False
        return True
    if inside(a) or inside(b):
        return 0.0
    d = min(T.seg_dist(p[0], p[1], a, b) for p in poly)
    for i in range(4):
        p, q = poly[i], poly[(i + 1) % 4]
        d = min(d, T.seg_dist(a[0], a[1], p, q), T.seg_dist(b[0], b[1], p, q))
        # proper crossing
        def ccw(A, B, C):
            return (C[1] - A[1]) * (B[0] - A[0]) > (B[1] - A[1]) * (C[0] - A[0])
        if ccw(a, p, q) != ccw(b, p, q) and ccw(a, b, p) != ccw(a, b, q):
            return 0.0
    return d


def check(specs):
    bad = []
    fps = [(s['label'], footprint(s)[0]) for s in specs]
    for name, pts in T.CORRIDORS.items():
        for a, b in zip(pts[:-1], pts[1:]):
            for lab, fp in fps:
                d = poly_seg_dist(fp, a, b)
                if d < T.CORRIDOR_HALF:
                    bad.append('corridor %s %s-%s hits %s (%.2f m)' % (name, a, b, lab, d))
    # footprint overlaps (shrink 5 cm, axis-aligned boxes only: all Vellmont yaws are multiples of 90)
    boxes = []
    for lab, fp in fps:
        xs = [p[0] for p in fp]; ys = [p[1] for p in fp]
        boxes.append((lab, min(xs) + 0.05, max(xs) - 0.05, min(ys) + 0.05, max(ys) - 0.05))
    for i in range(len(boxes)):
        for j in range(i + 1, len(boxes)):
            a, b = boxes[i], boxes[j]
            if a[1] > b[2] and b[1] > a[2] and a[3] > b[4] and b[3] > a[4]:
                bad.append('overlap %s / %s' % (a[0], b[0]))
    return bad


if __name__ == '__main__':
    specs, fillers = plan()
    from collections import Counter
    c = Counter(s['_seg'] for s in specs)
    for s in specs:
        if s['_seg'] in ('massing',):
            continue
        fp, b = footprint(s)
        print('%-28s %-8s bays %s st %s w %5.1f eaves %4.1f h %4.1f  x %6.1f..%6.1f y %6.1f..%6.1f' % (
            s['label'], s['type'], s.get('bays', '-'), s.get('storeys', '-'), b.W, b.eaves, b.height(),
            min(p[0] for p in fp), max(p[0] for p in fp), min(p[1] for p in fp), max(p[1] for p in fp)))
    print('fillers', [(f['name'], round(f['w'], 2)) for f in fillers])
    print('counts', dict(c))
    for m in check(specs):
        print('CHECK', m)
