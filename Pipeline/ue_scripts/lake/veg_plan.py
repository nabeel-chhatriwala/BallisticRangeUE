# LAKE: decide what happens to every instanced mesh instance in the carved area (run in WSL after carve.py):
#   underwater / waterline (new ground < LEVEL + WET_M)   -> remove (plants, cards, clutter); rocks / stones are kept and
#                                                            dropped onto the new bottom
#   dry ground whose height changed (the bank)              -> moved down / up by the ground change
# Input: out/region.json (dump_region.py on the ORIGINAL levels), out/h_*_orig.r16, out/carve_*.r16, out/carve.json
# Output: out/veg_plan.json {level: [[actor_label, comp_name, [remove idx...], [[idx, dz_cm]...]], ...]}
import json
import numpy as np

O = '/mnt/c/Users/confido_employee/ue_scripts/lake/out/'
c = json.load(open(O + 'carve.json'))
LEVEL = c['level_cm'] / 100.0
WET_M = 0.12
ROCKY = ('stone', 'rock', 'boulder', 'peb', 'gravel')

NN, NM = 1017, 4159
Hn0 = np.fromfile(O + 'h_near_orig.r16', '<u2').reshape(NN, NN).astype(np.float64)
Hm0 = np.fromfile(O + 'h_main_orig.r16', '<u2').reshape(NM, NM).astype(np.float64)
Hn1 = Hn0.copy(); Hm1 = Hm0.copy()
x1, y1, x2, y2 = c['near_rect']; Hn1[y1:y2 + 1, x1:x2 + 1] = np.fromfile(O + 'carve_near.r16', '<u2').reshape(y2 - y1 + 1, x2 - x1 + 1)
x1, y1, x2, y2 = c['main_rect']; Hm1[y1:y2 + 1, x1:x2 + 1] = np.fromfile(O + 'carve_main.r16', '<u2').reshape(y2 - y1 + 1, x2 - x1 + 1)


def samp(H, fx, fy):
    ix = np.clip(np.floor(fx).astype(int), 0, H.shape[1] - 2); iy = np.clip(np.floor(fy).astype(int), 0, H.shape[0] - 2)
    tx = fx - ix; ty = fy - iy
    return (H[iy, ix] * (1 - tx) + H[iy, ix + 1] * tx) * (1 - ty) + (H[iy + 1, ix] * (1 - tx) + H[iy + 1, ix + 1] * tx) * ty


def ground(xcm, ycm, new):
    """landscape height (m) at world cm; near landscape where it exists, else main"""
    xcm = np.asarray(xcm, float); ycm = np.asarray(ycm, float)
    innear = (xcm >= -2200) & (xcm <= 23200) & (ycm >= -12800) & (ycm <= 12600)
    hn = samp(Hn1 if new else Hn0, (xcm + 2200) / 25.0, (ycm + 12800) / 25.0)
    hm = samp(Hm1 if new else Hm0, (xcm + 211000) / 200.0, (ycm + 415800) / 200.0)
    zn = (hn - 32768.0) * 4.0 / 128.0 / 100.0
    zm = ((hm - 32768.0) * 75.0 / 128.0 + 17200.0) / 100.0
    return np.where(innear, zn, zm)


r = json.load(open(O + 'region.json'))
inst = r['inst']
X = np.array([i[5] for i in inst]); Y = np.array([i[6] for i in inst])
g0 = ground(X, Y, False); g1 = ground(X, Y, True)
dz = g1 - g0
plan = {}
nrem = nshift = 0
for k, i in enumerate(inst):
    if abs(dz[k]) < 0.01:
        continue
    lvl, lab, comp, mesh, idx = i[0], i[1], i[2], i[3], i[4]
    rocky = any(t in mesh.lower() for t in ROCKY)
    key = (lab, comp)
    e = plan.setdefault(lvl, {}).setdefault(key, [[], []])
    if g1[k] < LEVEL + WET_M and not rocky:
        e[0].append(idx); nrem += 1
    else:
        e[1].append([idx, round(float(dz[k]) * 100.0, 2)]); nshift += 1
out = {lvl: [[lab, comp, v[0], v[1]] for (lab, comp), v in d.items()] for lvl, d in plan.items()}
json.dump(out, open(O + 'veg_plan.json', 'w'))
print('remove', nrem, 'shift', nshift)
for lvl, d in out.items():
    print(lvl, 'comps', len(d), 'remove', sum(len(e[2]) for e in d), 'shift', sum(len(e[3]) for e in d))
# decals / non-instanced actors inside the water footprint (for information; decals are handled in veg_apply.py)
for a in r['actors']:
    if 'o' not in a or 'TextRender' in a['cls']:
        continue
    o = a['o']; e_ = a['e']
    if e_[0] > 3000 or e_[1] > 3000:
        continue
    gg = ground(o[0], o[1], True); g00 = ground(o[0], o[1], False)
    if abs(gg - g00) > 0.01:
        print('ACTOR in carve area:', a['lvl'], a['cls'], a['label'], 'xy m (%.1f, %.1f) ground %.2f -> %.2f' % (o[0] / 100, o[1] / 100, g00, gg))
