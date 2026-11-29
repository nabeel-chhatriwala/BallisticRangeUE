"""Understory shrubs around the forest trees (VEG2 goal 3: wooded hills must not read as bare brown floor).
   ~/ai-video/venv/bin/python -I prep_understory.py
Input: range agent's tree instance buffers (ue_scripts/range/ue/veg_<tree>.f32 = N x 10 f32: loc cm, quat xyzw, scale),
       landscape heights from the terrain agent's main.r16 / near.r16 (+ meta.json) -> exact UE ground z.
Output: veg2/ue/under_<shrub>.f32 (same layout), under.json."""
import json, os
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
RUE = os.path.join(HERE, "..", "range", "ue")
TD = os.path.join(HERE, "..", "terrain", "data")
OUT = os.path.join(HERE, "ue")
os.makedirs(OUT, exist_ok=True)
meta = json.load(open(os.path.join(TD, "meta.json")))
rng = np.random.default_rng(1234)


def land(name):
    m = meta[name]
    n = m["size"]
    H = np.fromfile(os.path.join(TD, m["file"]), dtype="<u2").reshape(n, n).astype(np.float32)
    return H, m


MH, MM = land("main")
NH, NM = land("near")


def sample(H, m, x, y):
    n = m["size"]
    lx, ly, lz = m["location_cm"]
    sx, sy, sz = m["scale"]
    fx = (x - lx) / sx
    fy = (y - ly) / sy
    inside = (fx >= 0) & (fy >= 0) & (fx <= n - 1.001) & (fy <= n - 1.001)
    fx = np.clip(fx, 0, n - 1.001); fy = np.clip(fy, 0, n - 1.001)
    i0 = np.floor(fx).astype(int); j0 = np.floor(fy).astype(int)
    u = fx - i0; v = fy - j0
    h00 = H[j0, i0]; h10 = H[j0, i0 + 1]; h01 = H[j0 + 1, i0]; h11 = H[j0 + 1, i0 + 1]
    # landscape triangles: split along the diagonal like the terrain agent's prep (u >= v)
    h = np.where(u >= v, h00 + (h10 - h00) * u + (h11 - h10) * v, h00 + (h01 - h00) * v + (h11 - h01) * u)
    return lz + (h - 32768.0) * sz / 128.0, inside


def ground_z(x, y):
    zn, inn = sample(NH, NM, x, y)
    zm, inm = sample(MH, MM, x, y)
    return np.where(inn, zn, zm)


trees = []
for sp in ("fir_a", "pine_a", "fir_b", "pine_b", "broad_a", "broad_b"):
    a = np.fromfile(os.path.join(RUE, "veg_%s.f32" % sp), dtype="<f4").reshape(-1, 10)
    trees.append(a[:, :3])
T = np.concatenate(trees)
# conservative: no understory inside the range compound (lanes / yard: near landscape rect)
x, y = T[:, 0], T[:, 1]
in_range = (x > -2500) & (x < 23500) & (y > -13000) & (y < 13000)
sel = (~in_range) & (rng.random(len(T)) < 0.42)
P = T[sel]
n = len(P)
ang = rng.random(n) * 2 * np.pi
r = rng.uniform(180, 520, n)
px = P[:, 0] + np.cos(ang) * r
py = P[:, 1] + np.sin(ang) * r
pz = ground_z(px, py)
# slope check: skip steep spots (> ~35 deg)
dz = np.abs(ground_z(px + 100, py) - ground_z(px - 100, py)) + np.abs(ground_z(px, py + 100) - ground_z(px, py - 100))
ok = dz < 140
px, py, pz = px[ok], py[ok], pz[ok] - 6.0          # sink 6 cm (shrub bases are not flat)
n = len(px)
yaw = rng.random(n) * 2 * np.pi
q = np.stack([np.zeros(n), np.zeros(n), np.sin(yaw / 2), np.cos(yaw / 2)], 1)
sc = rng.uniform(0.7, 1.35, n)
kind = rng.choice(3, n, p=[0.38, 0.37, 0.25])
out = {"species": []}
for k, sp in enumerate(("shrub_a", "shrub_b", "sapling")):
    m = kind == k
    buf = np.hstack([px[m, None], py[m, None], pz[m, None], q[m], np.repeat(sc[m, None], 3, 1)]).astype("<f4")
    fn = "under_%s.f32" % sp
    buf.tofile(os.path.join(OUT, fn))
    out["species"].append({"id": sp, "count": int(m.sum()), "file": fn})
    print(sp, int(m.sum()))
json.dump(out, open(os.path.join(OUT, "under.json"), "w"), indent=1)
print("trees", len(T), "understory", n)
# sanity: landscape z at the tree positions vs the trees' own z (Godot height_at): should agree to a few cm
dzt = ground_z(T[:, 0], T[:, 1]) - T[:, 2]
print("tree z check: median %.1f cm, p95 |dz| %.1f cm" % (np.median(dzt), np.percentile(np.abs(dzt), 95)))
