# ground scatter instances vs berm surface (terrain.glb B_*): reports instances whose pivot is far above/below the berm
import glb, json, numpy as np, os, sys
RUE = '/mnt/c/Users/confido_employee/ue_scripts/range/ue'
M = {n: (P, I) for n, P, I, *_ in glb.read('/mnt/c/Users/confido_employee/BallisticRange/range/data/terrain.glb') if n.startswith('B_')}
def berm_h(gx, gz):
    """max berm surface height (godot y) at points (gx, gz) or nan"""
    out = np.full(len(gx), np.nan)
    for n, (P, I) in M.items():
        lo, hi = P.min(0), P.max(0)
        sel = np.nonzero((gx >= lo[0]) & (gx <= hi[0]) & (gz >= lo[2]) & (gz <= hi[2]))[0]
        if not len(sel): continue
        A, B, C = P[I[:, 0]][:, [0, 2]], P[I[:, 1]][:, [0, 2]], P[I[:, 2]][:, [0, 2]]
        Ay, By, Cy = P[I[:, 0], 1], P[I[:, 1], 1], P[I[:, 2], 1]
        for k in sel:
            p = np.array([gx[k], gz[k]])
            v0 = B - A; v1 = C - A; v2 = p - A
            d = v0[:, 0] * v1[:, 1] - v1[:, 0] * v0[:, 1]
            ok = np.abs(d) > 1e-12
            u = np.where(ok, (v2[:, 0] * v1[:, 1] - v1[:, 0] * v2[:, 1]) / np.where(ok, d, 1), -1)
            v = np.where(ok, (v0[:, 0] * v2[:, 1] - v2[:, 0] * v0[:, 1]) / np.where(ok, d, 1), -1)
            m = (u >= -1e-6) & (v >= -1e-6) & (u + v <= 1 + 1e-6)
            if m.any():
                h = (Ay + u * (By - Ay) + v * (Cy - Ay))[m].max()
                out[k] = h if np.isnan(out[k]) else max(out[k], h)
    return out
if __name__ == '__main__':
    J = json.load(open(RUE + '/veg.json'))
    rep = {}
    for s in J['species']:
        if s['kind'] not in ('ground', 'grass', 'flower'): continue
        a = np.fromfile(os.path.join(RUE, s['file']), dtype='<f4').reshape(-1, 10)
        gx, gz, gy = a[:, 1] / 100, -a[:, 0] / 100, a[:, 2] / 100
        near = np.nonzero((gx > -170) & (gx < 5) & (gz > -912) & (gz < 0))[0]
        if not len(near): continue
        h = berm_h(gx[near], gz[near])
        on = ~np.isnan(h)
        if not on.any(): continue
        dz = gy[near][on] - h[on]
        rep[s['id']] = (int(on.sum()), float(np.percentile(dz, 5)), float(np.median(dz)), float(np.percentile(dz, 95)), int((dz > 0.15).sum()), int((dz < -0.3).sum()))
        print(s['id'], 'on berm', on.sum(), 'dz p5/med/p95 %.2f %.2f %.2f' % rep[s['id']][1:4], 'above15cm', rep[s['id']][4], 'below30cm', rep[s['id']][5])
