# W9 MHCLOTH (secondary): body-skin detail for the visible hands / forearms, in the skin's UV0 (MakeHuman skin atlas, UE v down).
#   python -I bake_skin.py <geo dir> <ue_assets_human2/tex> <out dir> <variant> [res=2048]
# Writes T_BRHC_<v>_SkinN.png: the variant's own skin normal map (if it has one) + anatomical skin creases baked from the body mesh and
# the skeleton: dorsal knuckle wrinkles over the PIP / DIP / MCP joints, palmar digital creases at the PIP / DIP joints, distal /
# proximal palmar creases, wrist (rascette) creases, elbow (olecranon) wrinkles. DirectX tangent normal in the UV0 frame (the skin's
# own UVs: the vertex tangents follow them, so the existing M_BRH_Skin NormalTex input reads it correctly).
# Also (once, variant "_tile"): T_BRHC_SkinMicro_N / _M = a 2048 tile of the skin micro-relief (the rhombic furrow lattice of
# the skin surface + pores at the furrow nodes) for M_BRH_Skin's DetailNormalTex / DetailMaskTex (two tilings in the master).
import sys, os, json, math
import numpy as np
from PIL import Image
from scipy import ndimage
from scipy.spatial import cKDTree

GEO, TEXIN, OUT, V = sys.argv[1:5]
R = int(sys.argv[5]) if len(sys.argv) > 5 else 2048
os.makedirs(OUT, exist_ok=True)
H2 = "/mnt/c/Users/confido_employee/ue_assets_human2"; H1 = "/mnt/c/Users/confido_employee/ue_assets_human"


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


if V == "_tile":
    # micro-relief tile: jittered lattice of furrow lines in two dominant directions (~ +-35 deg to the tile axes, as on the
    # back of the hand / forearm), 0.7-1.2 mm cells for a ~1.1 cm tile (the master tiles it 120x over the ~135 cm/UV skin atlas),
    # pores (0.08-0.15 mm) at a subset of the nodes. Height in arbitrary units -> normal; mask: R cavity (1 = flat), G roughness
    # variation, B tone variation (LOOK's DetailMaskTex channel use).
    S = 2048; rng = np.random.default_rng(7)
    y, x = np.mgrid[0:S, 0:S].astype(np.float32) / S
    h = np.zeros((S, S), np.float32)
    for ang, n_lines, depth, wamp in ((33, 24, 0.75, 0.11), (-36, 22, 0.7, 0.11), (80, 10, 0.45, 0.13), (5, 40, 0.3, 0.14), (-70, 36, 0.3, 0.14)):
        a = math.radians(ang)
        # periodic coordinate along the normal of the line family: integer frequencies keep the tile seamless
        kx, ky = round(n_lines * math.cos(a)), round(n_lines * math.sin(a))
        ph = (kx * x + ky * y)
        warp = ndimage.gaussian_filter(rng.standard_normal((64, 64)).astype(np.float32), 2, mode="wrap")
        warp = np.asarray(Image.fromarray(warp).resize((S, S), Image.BICUBIC)) / max(warp.std(), 1e-6)
        ph = ph + wamp * warp
        d = np.abs(ph - np.round(ph))                # distance to the nearest line (in periods)
        wd = 0.06 if n_lines < 30 else 0.08
        # broken furrows: modulate the depth along the line
        brk = ndimage.gaussian_filter(rng.random((128, 128)).astype(np.float32), 1.5, mode="wrap")
        brk = np.asarray(Image.fromarray(brk).resize((S, S), Image.BICUBIC))
        h -= depth * np.exp(-(d / wd) ** 2) * smoothstep(0.3, 0.6, brk)
    # pores
    pts = rng.random((2600, 2)).astype(np.float32)
    kd = cKDTree(pts, boxsize=1.0)
    dist, _ = kd.query(np.stack([x.ravel(), y.ravel()], 1).astype(np.float32), k=1)
    dist = dist.reshape(S, S)
    h -= 0.9 * np.exp(-(dist / 0.0026) ** 2)
    h = ndimage.gaussian_filter(h, 1.0, mode="wrap")
    gy, gx = np.gradient(h)
    k = 9.0
    n = np.dstack([-gx * k, -gy * k, np.ones_like(h)]); n /= np.linalg.norm(n, axis=2, keepdims=True)
    cav = np.clip(1.0 + (h - ndimage.gaussian_filter(h, 6, mode="wrap")) * 0.6, 0, 1)
    rv = ndimage.gaussian_filter(rng.random((S // 16, S // 16)).astype(np.float32), 1.0, mode="wrap")
    rv = np.asarray(Image.fromarray(rv).resize((S, S), Image.BICUBIC))
    tv = ndimage.gaussian_filter(rng.random((S // 32, S // 32)).astype(np.float32), 1.0, mode="wrap")
    tv = np.asarray(Image.fromarray(tv).resize((S, S), Image.BICUBIC))
    Image.fromarray((np.clip(n * 0.5 + 0.5, 0, 1) * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(OUT, "T_BRHC_SkinMicro_N.png"))
    M = np.dstack([cav, np.clip(0.5 + (rv - rv.mean()) * 3 + (1 - cav) * 0.3, 0, 1), np.clip(0.5 + (tv - tv.mean()) * 3, 0, 1)])
    Image.fromarray((M * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(OUT, "T_BRHC_SkinMicro_M.png"))
    print("MHCLOTH skin micro tile written")
    sys.exit(0)

d = np.load(os.path.join(GEO, "skin_%s.npz" % V))
P0, N0, tri0 = d["P"], d["N"], d["tri"]
uv = d["tuv0"].astype(np.float64).copy(); uv[..., 1] = 1.0 - uv[..., 1]
key = np.round(P0 / 0.002).astype(np.int64)
_, wid, inv = np.unique(key, axis=0, return_index=True, return_inverse=True)
tri = inv.ravel()[tri0]
used, tri = np.unique(tri, return_inverse=True); tri = tri.reshape(-1, 3)
P = P0[wid[used]]; Nv = N0[wid[used]]
src = H2 if V.endswith("h") else H1
man = json.load(open(os.path.join(src, V, "manifest.json")))
J = {k: np.array([x[0], -x[1], x[2]], np.float64) for k, x in man["joints_ue_cm"].items()}
T = len(tri)
TID = -np.ones((R, R), np.int32); BA = np.zeros((R, R, 3), np.float32)
for t in range(T):
    p = uv[t] * R
    x0, y0 = np.floor(p.min(0) - 0.5).astype(int); x1, y1 = np.ceil(p.max(0) + 0.5).astype(int)
    x0, y0 = max(x0, 0), max(y0, 0); x1, y1 = min(x1, R - 1), min(y1, R - 1)
    if x1 < x0 or y1 < y0:
        continue
    xs, ys = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
    (ax, ay), (bx, by), (cx, cy) = p
    den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
    if abs(den) < 1e-12:
        continue
    l1 = ((by - cy) * (xs - cx) + (cx - bx) * (ys - cy)) / den
    l2 = ((cy - ay) * (xs - cx) + (ax - cx) * (ys - cy)) / den
    l3 = 1 - l1 - l2
    ins = (l1 >= -1e-4) & (l2 >= -1e-4) & (l3 >= -1e-4)
    if ins.any():
        yy = (ys[ins] - 0.5).astype(int); xx = (xs[ins] - 0.5).astype(int)
        TID[yy, xx] = t; BA[yy, xx] = np.stack([l1[ins], l2[ins], l3[ins]], 1)
filled = TID >= 0
tt = np.where(filled, TID, 0)
POS = (P[tri[tt]] * BA[..., None]).sum(2)
NRM = (Nv[tri[tt]] * BA[..., None]).sum(2); NRM /= np.maximum(np.linalg.norm(NRM, axis=2, keepdims=True), 1e-9)
# cm per texel (local, per triangle)
a3 = 0.5 * np.linalg.norm(np.cross(P[tri[:, 1]] - P[tri[:, 0]], P[tri[:, 2]] - P[tri[:, 0]]), axis=1)
e1 = uv[:, 1] - uv[:, 0]; e2 = uv[:, 2] - uv[:, 0]
auv = 0.5 * np.abs(e1[:, 0] * e2[:, 1] - e1[:, 1] * e2[:, 0])
cmuv_t = np.sqrt(a3 / np.maximum(auv, 1e-12))
cmt = np.where(filled, cmuv_t[tt] / R, 0.1)
h = np.zeros((R, R), np.float32)
age = float(man.get("age_years", 35))
agek = 0.7 + 0.6 * np.clip((age - 25) / 35.0, 0, 1)          # deeper creases with age
nz = ndimage.gaussian_filter(np.random.default_rng(3).standard_normal((R // 16, R // 16)).astype(np.float32), 1.2)
nz = np.asarray(Image.fromarray(nz).resize((R, R), Image.BICUBIC)) / max(nz.std(), 1e-6)
for s in ("l", "r"):
    if "hand_" + s not in J:
        continue
    f_ax = J["middle_01_" + s] - J["middle_metacarpal_" + s]; f_ax /= np.linalg.norm(f_ax)
    across = J["pinky_01_" + s] - J["index_01_" + s]; across /= np.linalg.norm(across)
    n0 = np.cross(f_ax, across); n0 /= np.linalg.norm(n0)
    if np.dot(J["thumb_03_" + s] - J["index_01_" + s], n0) > 0:   # the thumb sits on the palm side
        n0 = -n0
    dorsal = n0
    side = (NRM * dorsal).sum(2)
    dors = smoothstep(0.15, 0.6, side); palm = smoothstep(0.15, 0.6, -side)

    def creases(c0, ax, rad_lat, offsets, width, depth, wsel, curve=0.0):
        rel = POS - c0
        al = (rel * ax).sum(2)
        lat = rel - al[..., None] * ax
        lr = np.linalg.norm(lat, axis=2)
        out = np.zeros((R, R), np.float32)
        for o in offsets:
            dd = np.abs(al - o - curve * lr ** 2 + 0.05 * nz)
            out -= depth * np.exp(-(dd / width) ** 2)
        return out * wsel * np.exp(-(lr / rad_lat) ** 2) * filled
    for fng in ("index", "middle", "ring", "pinky"):
        j1, j2, j3 = J.get("%s_01_%s" % (fng, s)), J.get("%s_02_%s" % (fng, s)), J.get("%s_03_%s" % (fng, s))
        if j1 is None or j2 is None or j3 is None:
            continue
        a12 = (j2 - j1) / np.linalg.norm(j2 - j1); a23 = (j3 - j2) / np.linalg.norm(j3 - j2)
        # dorsal knuckle wrinkles: 3-5 lines over ~7 mm at the PIP, 2-3 over ~4 mm at the DIP (skin slack over the flexion axis)
        h += agek * creases(j2, a12, 0.9, [-0.32, -0.16, 0.0, 0.15, 0.3], 0.035, 0.018, dors, curve=0.25)
        h += agek * creases(j3, a23, 0.75, [-0.15, 0.0, 0.13], 0.03, 0.013, dors, curve=0.3)
        h += 0.6 * agek * creases(j1, a12, 1.0, [-0.2, 0.0, 0.2], 0.04, 0.01, dors, curve=0.15)
        # palmar digital creases: one (double at the PIP) deep line at each interphalangeal joint, the proximal digital crease
        h += creases(j2, a12, 1.1, [-0.06, 0.06], 0.025, 0.03, palm)
        h += creases(j3, a23, 0.9, [0.0], 0.025, 0.025, palm)
        h += creases(j1, a12, 1.1, [0.55], 0.03, 0.025, palm)
    # palm: distal + proximal transverse creases (lines across the palm ~1.5 / 3 cm proximal to the finger bases)
    hc = 0.5 * (J["index_01_" + s] + J["pinky_01_" + s])
    h += creases(hc, f_ax, 4.5, [-1.6, -3.0], 0.04, 0.03, palm, curve=0.05)
    # wrist (rascette) creases on the palmar side, elbow (olecranon) wrinkles on the back of the elbow
    w0 = J["hand_" + s]; wa = J["middle_metacarpal_" + s] - w0; wa /= np.linalg.norm(wa)
    h += creases(w0, wa, 3.5, [-0.1, 0.35, 0.8], 0.04, 0.02, palm)
    e0 = J["lowerarm_" + s]; ea = J["hand_" + s] - e0; ea /= np.linalg.norm(ea)
    ua = e0 - J["upperarm_" + s]; ua /= np.linalg.norm(ua)
    back = -(np.cross(ea, ua)); back = back / max(np.linalg.norm(back), 1e-6)
    bside = smoothstep(0.0, 0.5, np.abs((NRM * (ea - ua)).sum(2)))   # the bent point of the elbow
    h += agek * creases(e0, ea, 3.0, [-1.0, -0.5, 0.0, 0.5, 1.0], 0.07, 0.02, bside, curve=0.08)
# fill the gutters, then normal (UV0 frame, DirectX: X = +u, Y = +v down)
_, (iy, ix) = ndimage.distance_transform_edt(~filled, return_indices=True)
h = h[iy, ix]; cmt = cmt[iy, ix]
gy, gx = np.gradient(h)
n = np.dstack([-gx / cmt, -gy / cmt, np.ones_like(h)]); n /= np.linalg.norm(n, axis=2, keepdims=True)
skn = man["materials"]["skin"].get("N")
if skn:
    no = np.asarray(Image.open(os.path.join(TEXIN, skn)).convert("RGB").resize((R, R), Image.LANCZOS), np.float32) / 127.5 - 1.0
    no[..., 1] *= -1.0   # MakeHuman normal maps are OpenGL (Y up)
    n = np.dstack([n[..., 0] * no[..., 2] + no[..., 0], n[..., 1] * no[..., 2] + no[..., 1], n[..., 2] * no[..., 2]])
    n /= np.linalg.norm(n, axis=2, keepdims=True)
Image.fromarray((np.clip(n * 0.5 + 0.5, 0, 1) * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(OUT, "T_BRHC_%s_SkinN.png" % V))
print("MHCLOTH skin %s: res %d, own normal map %s, crease texels %d" % (V, R, skn, int((np.abs(h) > 0.003).sum())))
