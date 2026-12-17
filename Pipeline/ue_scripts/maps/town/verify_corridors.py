# W14 TOWN (ue-py): verify the AI corridors against what is actually placed (actor bounds), per mission:
#   m2 corridors vs Structures + Clutter + Veg + Dress_fair;  m6 corridors vs Structures + Clutter + Veg + Dress_curfew.
# Ignored: landscape, lights, things entirely above 2.4 m (bunting, lamp heads, balconies) and flat things <= 0.16 m high
# (kerbs, carpets, cables; contract: kerbs <= 15 cm). Corridor end points may touch their destination's cover object
# (listed in ALLOW). Writes data/corridor_check.json and logs TOWNV lines.
import json, math, sys, unreal
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/town')
import townlib as K
import town_layout as T

L = K.L
LEVELS = {'m2': ['Town_Structures', 'Town_Clutter', 'Town_Veg', 'Town_Dress_fair'],
          'm6': ['Town_Structures', 'Town_Clutter', 'Town_Veg', 'Town_Dress_curfew']}
# destination cover the scripted move ends against on purpose
ALLOW = {'m2_rope_and_evac': ['car_suv'], 'm6_bg2': ['Town_Kiosk'], 'm6_bg1': [], 'm6_isd1': ['van_isd'], 'm6_isd2': ['van_isd'],
         'm6_isd3': ['van_isd'], 'm6_isd4': ['van_isd'], 'm6_crd1': ['van_isd'], 'm6_crd2': ['van_isd']}


def box_seg_dist(x0, x1, y0, y1, a, b):
    # distance between an axis-aligned rectangle and a segment (sampled; corridors are short)
    n = max(2, int(math.dist(a, b) / 0.25))
    best = 1e9
    for i in range(n + 1):
        t = i / n
        px, py = a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t
        dx = max(x0 - px, 0.0, px - x1); dy = max(y0 - py, 0.0, py - y1)
        best = min(best, math.hypot(dx, dy))
    return best


# mission spawnable areas that dress / clutter must leave empty (the story props + actors spawn there at runtime)
KEEP = {'m2': [('m2_podium_rope_bbq', 1.5, 12.5, -3.0, 12.5)],                       # podium, rope line, crowd, BBQ canopy
        'm6': [('m6_cover_jerseys', -0.5, 2.5, -3.0, 3.0)]}                          # jersey barriers at T0
out = {}
for mission, levels in LEVELS.items():
    bad = []
    for lv in levels:
        K.open_level(lv)
        for act in unreal.GameplayStatics.get_all_actors_of_class(K.world(), unreal.Actor):
            if isinstance(act, (unreal.Light, unreal.LandscapeProxy, unreal.WorldSettings)) or act.get_class().get_name() in (
                    'Brush', 'DefaultPhysicsVolume', 'LevelBounds', 'SkyAtmosphere', 'ExponentialHeightFog', 'PostProcessVolume'):
                continue
            o, e = act.get_actor_bounds(False)
            if e.x <= 0 and e.y <= 0:
                continue
            zmin, zmax = (o.z - e.z) / 100.0, (o.z + e.z) / 100.0
            gz = K.gz(o.x / 100.0, o.y / 100.0)
            if zmin - gz > 2.4 or (zmax - gz) <= 0.16:
                continue
            lab = act.get_actor_label()
            if lab.startswith('Veg_') or 'Bunting' in lab:
                continue           # trees: validated per instance in town_layout (HISM bounds span the whole set);
                                   # bunting: no collision, strings >= 4.5 m up (actor bounds include its root at the origin)
            x0, x1, y0, y1 = (o.x - e.x) / 100, (o.x + e.x) / 100, (o.y - e.y) / 100, (o.y + e.y) / 100
            for kname, kx0, kx1, ky0, ky1 in KEEP[mission]:
                if x0 < kx1 and x1 > kx0 and y0 < ky1 and y1 > ky0:
                    bad.append({'corridor': kname, 'actor': lab, 'level': lv, 'dist': 0.0,
                                'box': [round(x0, 2), round(x1, 2), round(y0, 2), round(y1, 2), round(zmin, 2), round(zmax, 2)]})
            for cname, pts in T.CORRIDORS.items():
                if not cname.startswith(mission):
                    continue
                if any(lab.startswith(p) for p in ALLOW.get(cname, [])):
                    continue
                for a, b in zip(pts[:-1], pts[1:]):
                    d = box_seg_dist(x0, x1, y0, y1, a, b)
                    if d < T.CORRIDOR_HALF:
                        bad.append({'corridor': cname, 'actor': lab, 'level': lv, 'dist': round(d, 2),
                                    'box': [round(x0, 2), round(x1, 2), round(y0, 2), round(y1, 2), round(zmin, 2), round(zmax, 2)]})
                        break
    out[mission] = bad
    L('TOWNV corridors %s: %d intrusions' % (mission, len(bad)))
    for b_ in bad[:60]:
        L('TOWNV   %s' % json.dumps(b_))
json.dump(out, open(K.DATA + '/corridor_check.json', 'w'), indent=1)
L('TOWNV_DONE')
