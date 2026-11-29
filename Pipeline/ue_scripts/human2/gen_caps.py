# HUMANASSET: cross-section textures for the dismemberment caps (stump + limb caps share one texture per sever point).
#   python3 gen_caps.py <variant_id>     -> ue_assets_human2/<id>/caps/T_BRH_<id>_cap_<joint>.png (+ _N.png normal map)
# Generated (CC0): layered tissue in the cut plane from the cap outline (manifest "caps": poly_cm, joint2d_cm, medial ref):
# epidermis/dermis rim -> lobular subcutaneous fat (thickness by site, sex and the variant's weight) -> skeletal muscle in
# fascicles with fascial septa -> bone (cortical ring + cancellous/marrow) at the joint's bone position, plus the main
# vessels / nerves of that level placed by anatomical direction (anterior = cap axis e1, medial = toward the midline).
# Sizes: adult long-bone and vessel diameters (Gray's Anatomy 41st ed. order of magnitude; design values scaled by limb size).
import json, math, os, sys
import numpy as np
from PIL import Image, ImageDraw

VID = sys.argv[1]
ROOT = "/mnt/c/Users/confido_employee/ue_assets_human2/" + VID
man = json.load(open(os.path.join(ROOT, "manifest.json")))
OUT = os.path.join(ROOT, "caps")
os.makedirs(OUT, exist_ok=True)
N = 512
female = man["sex"] == "female"
wmac = man.get("weight_macro", 0.5)
fat_scale = (0.55 + 1.5 * max(0.0, wmac - 0.25)) * (1.35 if female else 1.0)
# subcutaneous fat thickness at each level, mm, for an average adult male (design values within published ranges:
# ultrasound SAT ~3-6 mm forearm/wrist/ankle, 5-12 mm arm/knee, 10-25 mm hip/thigh, 3-8 mm neck)
FAT_MM = {"neck": 5, "shoulder": 9, "elbow": 5, "wrist": 2.5, "hip": 16, "knee": 7, "ankle": 3}
SKIN_MM = 2.0
# structures: (kind, anterior cm, medial cm, radius cm [, rx, ry ellipse]) relative to the joint bone position, per level
S = {
    "neck": [("vert", 0.0, 0.0, 1.6), ("cord", -1.6, 0.0, 0.55), ("trachea", 3.6, 0.0, 1.0), ("esoph", 2.1, 0.0, 0.6),
             ("artery", 2.6, 2.4, 0.38), ("artery", 2.6, -2.4, 0.38), ("vein", 2.3, 3.2, 0.55), ("vein", 2.3, -3.2, 0.55),
             ("nerve", 1.8, 2.8, 0.18), ("nerve", 1.8, -2.8, 0.18)],
    "shoulder": [("bone", 0.0, 0.0, 2.3), ("artery", 0.8, 2.6, 0.45), ("vein", 0.4, 3.1, 0.6), ("nerve", 1.2, 2.2, 0.3), ("nerve", 0.3, 2.3, 0.25)],
    "elbow": [("bone", 0.0, 0.0, 1.45), ("artery", 1.8, 1.0, 0.25), ("vein", 1.7, 1.5, 0.3), ("nerve", 1.6, 1.6, 0.18), ("nerve", -1.0, 1.4, 0.16),
              ("vein", 2.4, -1.6, 0.25), ("vein", 2.5, 1.9, 0.22)],
    "wrist": [("bone2", 0.0, -1.1, 1.05, 1.05, 0.75), ("bone", -0.1, 1.3, 0.62), ("artery", 0.9, -1.6, 0.14), ("artery", 0.9, 1.6, 0.14),
              ("nerve", 1.1, 0.1, 0.2), ("nerve", 0.9, 1.3, 0.13)] + [("tendon", 0.85, x, 0.2) for x in (-0.9, -0.4, 0.2, 0.7)]
             + [("tendon", -1.0, x, 0.17) for x in (-1.4, -0.7, 0.0, 0.6)],
    "hip": [("bone", 0.0, 0.0, 2.4), ("artery", 3.2, 1.6, 0.48), ("vein", 3.0, 2.6, 0.6), ("nerve", 3.3, 0.5, 0.35), ("nerve", -3.5, 0.6, 0.45)],
    "knee": [("bone2", 0.0, 0.0, 3.6, 2.7, 3.9), ("patella", 3.3, 0.0, 1.4, 0.9, 2.0), ("artery", -2.6, 0.2, 0.32), ("vein", -2.7, -0.5, 0.4),
             ("nerve", -2.9, -1.2, 0.25), ("tendon", 1.5, 3.0, 0.4)],
    "ankle": [("bone2", 0.3, 0.2, 1.5, 1.6, 1.35), ("bone", -0.4, -1.9, 0.6), ("tendon", -3.0, 0.0, 0.7, 1.1, 0.55),
              ("artery", 1.6, 0.4, 0.14), ("artery", -1.6, 1.4, 0.14), ("vein", -1.7, 1.8, 0.2), ("nerve", -1.8, 1.0, 0.16)] +
             [("tendon", 1.6, x, 0.25) for x in (-0.8, 0.0, 0.9)],
}
# limb scale relative to an average adult male (bone / vessel sizes scale with the cut radius)
REF_R = {"neck": 5.8, "shoulder": 7.0, "elbow": 4.4, "wrist": 2.9, "hip": 9.5, "knee": 5.9, "ankle": 3.6}  # equivalent radius sqrt(A/pi), cm
rng = np.random.default_rng(7)
yy, xx = np.mgrid[0:N, 0:N]


def worley(npts, seed):
    r = np.random.default_rng(seed)
    pts = r.uniform(0, N, (npts, 2))
    d1 = np.full((N, N), 1e9); d2 = np.full((N, N), 1e9)
    for px, py in pts:
        dx = np.minimum(np.abs(xx - px), N - np.abs(xx - px)); dy = np.minimum(np.abs(yy - py), N - np.abs(yy - py))
        d = np.sqrt(dx * dx + dy * dy)
        nd2 = np.where(d < d1, d1, np.minimum(d2, d))
        d1 = np.minimum(d1, d); d2 = nd2
    return d1, d2


def smooth_noise(scale, seed):
    r = np.random.default_rng(seed)
    g = r.uniform(0, 1, (N // scale + 2, N // scale + 2))
    img = Image.fromarray((g * 255).astype(np.uint8)).resize((N + 2 * scale, N + 2 * scale), Image.BICUBIC)
    return np.asarray(img, dtype=np.float32)[scale:scale + N, scale:scale + N] / 255.0


W1, W2 = worley(260, 3)
fascicle_edge = np.clip((W2 - W1) / 6.0, 0, 1)          # 0 on fascicle borders (perimysium)
FW1, FW2 = worley(900, 5)
fat_lobule = np.clip((FW2 - FW1) / 4.0, 0, 1)
n1 = smooth_noise(16, 11); n2 = smooth_noise(5, 12); n3 = smooth_noise(40, 13)

for j, c in man.get("caps", {}).items():
    level = j.split("_")[0]
    R = c["radius_cm"]
    k = N / (2.0 * R)  # px per cm

    def px(x, y):  # plane cm (e1 = anterior, e2) -> pixel (col, row); row 0 = top = v 1
        return (0.5 + x / (2 * R)) * N, (1.0 - (0.5 + y / (2 * R))) * N
    poly = [px(x, y) for x, y in c["poly_cm"]]
    m_img = Image.new("L", (N, N), 0)
    ImageDraw.Draw(m_img).polygon(poly, fill=255)
    inside = np.asarray(m_img) > 0
    # distance to the outline (px)
    P = np.array(poly)
    dist = np.full((N, N), 1e9)
    for i in range(len(P)):
        a, b = P[i], P[(i + 1) % len(P)]
        ab = b - a; L2 = max(ab.dot(ab), 1e-9)
        t = np.clip(((xx - a[0]) * ab[0] + (yy - a[1]) * ab[1]) / L2, 0, 1)
        dx = xx - (a[0] + t * ab[0]); dy = yy - (a[1] + t * ab[1])
        dist = np.minimum(dist, np.sqrt(dx * dx + dy * dy))
    dcm = dist / k
    jx, jy = c["joint2d_cm"]
    # medial direction in plane coords
    if c.get("medialRef2d_cm"):
        mv = np.array(c["medialRef2d_cm"]) - np.array([jx, jy])
        mv = mv / (np.linalg.norm(mv) + 1e-9)
    else:
        mv = np.array([0.0, 1.0])
    av = np.array([1.0, 0.0])  # anterior = e1
    if abs(mv.dot(av)) > 0.9:
        mv = np.array([0.0, 1.0])
    mv = mv - av * mv.dot(av); mv /= np.linalg.norm(mv) + 1e-9
    pc = np.array(c["poly_cm"]); area = 0.5 * abs(np.dot(pc[:, 0], np.roll(pc[:, 1], 1)) - np.dot(pc[:, 1], np.roll(pc[:, 0], 1)))
    req = math.sqrt(area / math.pi)
    scale = max(0.7, min(1.35, req / REF_R.get(level, req)))
    fat_cm = FAT_MM.get(level, 5) * 0.1 * fat_scale
    skin_cm = SKIN_MM * 0.1
    # base layers
    col = np.zeros((N, N, 3), np.float32); h = np.zeros((N, N), np.float32)
    muscle = np.stack([0.42 + 0.12 * n2, 0.05 + 0.03 * n2, 0.05 + 0.02 * n2], -1) * (0.72 + 0.28 * fascicle_edge[..., None])
    peri = (1 - fascicle_edge) ** 4
    muscle = muscle * (1 - peri[..., None] * 0.4) + np.array([0.75, 0.55, 0.5]) * peri[..., None] * 0.4
    col[:] = muscle; h[:] = 0.15 * fascicle_edge
    # fascial septa: a few radial lines from the bone toward the skin
    ang = np.arctan2((yy - px(jx, jy)[1]), (xx - px(jx, jy)[0]))
    for a0 in rng.uniform(-math.pi, math.pi, 4):
        da = np.abs(np.angle(np.exp(1j * (ang - a0))))
        sep = np.exp(-(da * np.hypot(xx - px(jx, jy)[0], yy - px(jx, jy)[1]) / 1.6) ** 2)
        col = col * (1 - sep[..., None] * 0.6) + np.array([0.82, 0.74, 0.68]) * sep[..., None] * 0.6
    fatband = (dcm < skin_cm + fat_cm) & (dcm >= skin_cm)
    fatcol = np.stack([0.93 - 0.08 * fat_lobule, 0.78 - 0.1 * fat_lobule, 0.36 + 0.1 * n2], -1)
    col[fatband] = fatcol[fatband]; h[fatband] = 0.35 + 0.25 * fat_lobule[fatband]
    skinband = dcm < skin_cm
    dermis = np.array([0.86, 0.62, 0.55]) * (0.9 + 0.1 * n2[..., None])
    col[skinband] = dermis[skinband]; h[skinband] = 0.5
    epi = dcm < 0.04
    col[epi] = col[epi] * 0.55

    def blob(cx, cy, rx, ry=None):
        ry = rx if ry is None else ry
        X, Y = px(cx, cy)
        # ellipse axes: rx along anterior (e1), ry along medial (rotated into the plane basis)
        ux = (xx - X) / k; uy = -(yy - Y) / k
        a = ux * av[0] + uy * av[1]; m = ux * mv[0] + uy * mv[1]
        return np.sqrt((a / rx) ** 2 + (m / ry) ** 2)
    for st in S.get(level, []):
        kind, ant, med, rad = st[0], st[1] * scale, st[2] * scale, st[3] * scale
        rx = st[4] * scale if len(st) > 4 else rad; ry = st[5] * scale if len(st) > 5 else rad
        cx = jx + ant * av[0] + med * mv[0]; cy = jy + ant * av[1] + med * mv[1]
        if kind in ("artery", "vein", "nerve", "tendon"):
            rx = ry = rad
        if kind == "bone2" or kind == "patella":
            kind = "bone"
        e = blob(cx, cy, rx, ry)
        if kind in ("bone", "vert"):
            cort = 0.14 if kind == "bone" else 0.2  # epiphyseal / vertebral level: thin cortex over cancellous bone
            outer = e <= 1.0
            inner = e <= 1.0 - cort
            col[outer] = np.array([0.9, 0.86, 0.76]) * (0.93 + 0.07 * n2[outer][:, None]); h[outer] = 1.0
            marrow = np.stack([0.55 + 0.25 * n1, 0.2 + 0.25 * n1, 0.1 + 0.08 * n2], -1) * (0.75 + 0.25 * fat_lobule[..., None])
            col[inner] = marrow[inner]; h[inner] = 0.75 + 0.15 * fat_lobule[inner]
            if kind == "vert":
                canal = blob(cx - 1.25 * scale * av[0], cy - 1.25 * scale * av[1], 0.7 * scale) <= 1.0
                col[canal] = np.array([0.15, 0.08, 0.06]); h[canal] = 0.2
        elif kind == "cord":
            o = e <= 1.0
            col[o] = np.array([0.88, 0.84, 0.74]); h[o] = 0.4
            g = blob(cx, cy, rad * 0.45, rad * 0.7) <= 1.0
            col[g] = np.array([0.7, 0.55, 0.5])
        elif kind == "trachea":
            o = e <= 1.0; lum = e <= 0.72
            col[o] = np.array([0.88, 0.85, 0.8]); h[o] = 0.6
            col[lum] = np.array([0.08, 0.04, 0.04]); h[lum] = -0.6
        elif kind == "esoph":
            o = e <= 1.0; lum = e <= 0.35
            col[o] = np.array([0.6, 0.25, 0.22]); h[o] = 0.3
            col[lum] = np.array([0.2, 0.06, 0.05]); h[lum] = -0.3
        elif kind == "artery":
            o = e <= 1.0; lum = e <= 0.62
            col[o] = np.array([0.85, 0.6, 0.58]); h[o] = 0.45
            col[lum] = np.array([0.42, 0.02, 0.02]); h[lum] = -0.5
        elif kind == "vein":
            o = e <= 1.0; lum = e <= 0.86
            col[o] = np.array([0.45, 0.2, 0.25]); h[o] = 0.3
            col[lum] = np.array([0.18, 0.02, 0.05]); h[lum] = -0.6
        elif kind == "nerve":
            o = e <= 1.0
            col[o] = np.array([0.93, 0.88, 0.7]) * (0.85 + 0.15 * fat_lobule[o][:, None]); h[o] = 0.5
        elif kind == "tendon":
            o = e <= 1.0
            col[o] = np.array([0.92, 0.9, 0.86]); h[o] = 0.55
    # fresh-cut sheen variation + blood film
    col *= (0.88 + 0.12 * n3[..., None])
    col = col * (1 - 0.25 * n1[..., None] * 0.4)
    col[~inside & (dcm > 0.5)] = np.array([0.35, 0.04, 0.03])  # outside the outline (never shown; keeps filtering clean)
    img = (np.clip(col, 0, 1) ** (1 / 2.2) * 255).astype(np.uint8)
    Image.fromarray(img, "RGB").save(os.path.join(OUT, "T_BRH_%s_cap_%s.png" % (VID, j)))
    hs = h * 3.0
    gx = (np.roll(hs, -1, 1) - np.roll(hs, 1, 1)) * 0.5; gy = (np.roll(hs, -1, 0) - np.roll(hs, 1, 0)) * 0.5
    nrm = np.dstack([-gx, gy, np.ones_like(hs)]); nrm /= np.linalg.norm(nrm, axis=2, keepdims=True)
    Image.fromarray(((nrm * 0.5 + 0.5) * 255).astype(np.uint8), "RGB").save(os.path.join(OUT, "T_BRH_%s_cap_%s_N.png" % (VID, j)))
    print("cap", j, "R %.1f cm r_eq %.1f fat %.1f mm scale %.2f" % (R, req, fat_cm * 10, scale))
