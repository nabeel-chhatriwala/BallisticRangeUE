# W9 MHCLOTH: UV1 texel density per garment (cm of garment per UV unit) from the bl_extract.py dumps.
#   python -I measure_uv.py <geo dir> <out.json>
# For every garment slot: area-weighted cm/UV (sqrt(sum A3d / sum Auv)), the per-triangle spread (p10 / p50 / p90),
# the texel size at 2048 px, and the UV1 islands (count, area share).
import sys, json, os, glob
import numpy as np

geo, out = sys.argv[1], sys.argv[2]
res = {}
for f in sorted(glob.glob(os.path.join(geo, "*.npz"))):
    v = os.path.basename(f)[:-4]
    d = np.load(f)
    P, tri, uv1, sl, slots = d["P"], d["tri"], d["tuv1"].astype(np.float64), d["tslot"], list(d["slots"])
    a = P[tri[:, 1]] - P[tri[:, 0]]; b = P[tri[:, 2]] - P[tri[:, 0]]
    A3 = 0.5 * np.linalg.norm(np.cross(a, b), axis=1)
    e1 = uv1[:, 1] - uv1[:, 0]; e2 = uv1[:, 2] - uv1[:, 0]
    Auv = 0.5 * np.abs(e1[:, 0] * e2[:, 1] - e1[:, 1] * e2[:, 0])
    res[v] = {}
    for si, s in enumerate(slots):
        m = (sl == si) & (Auv > 1e-12) & (A3 > 1e-8)
        if not m.any():
            continue
        cmuv = float(np.sqrt(A3[m].sum() / Auv[m].sum()))
        per = np.sqrt(A3[m] / Auv[m])
        w = A3[m] / A3[m].sum()
        o = np.argsort(per); cw = np.cumsum(w[o])
        pct = {p: float(per[o][np.searchsorted(cw, p / 100.0)]) for p in (10, 50, 90)}
        umin, umax = uv1[m].reshape(-1, 2).min(0), uv1[m].reshape(-1, 2).max(0)
        res[v][s] = {"cm_per_uv": round(cmuv, 2), "p10": round(pct[10], 2), "p50": round(pct[50], 2), "p90": round(pct[90], 2),
                     "mm_per_texel_2k": round(cmuv * 10 / 2048, 3), "area_m2": round(float(A3[m].sum()) / 1e4, 3),
                     "uv_used": round(float(Auv[m].sum()), 3), "uv_bbox": [round(float(x), 3) for x in (*umin, *umax)], "tris": int(m.sum())}
        print("%-5s %-32s %7.1f cm/UV (p10 %.1f p50 %.1f p90 %.1f)  %.2f mm/texel@2k  %.2f m2  uv used %.2f" % (
            v, s, cmuv, pct[10], pct[50], pct[90], cmuv * 10 / 2048, A3[m].sum() / 1e4, Auv[m].sum()))
json.dump(res, open(out, "w"), indent=1)
