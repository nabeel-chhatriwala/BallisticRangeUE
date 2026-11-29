# W4 BLOOD: procedural textures + meshes for /Game/BRHuman/Blood (run in WSL: python3 gen_blood_assets.py).
#   tex/T_BRB_Stains.png   4 x 4 atlas (512 px cells) of stain shapes, RGBA linear:
#                          R coverage (soft edge), G thickness (dome + coffee-ring rim), B rim band (dries / darkens first),
#                          A fine detail (spines / satellites / fibre noise)
#     cells: 0-3 round (clean edge, low We), 4-7 splash with spines + satellites (~6 / 10 / 16 / 22 spines),
#            8-9 elongated with a tail + satellite toward +U (exclamation mark, grazing), 10-11 scalloped (rough surface),
#            12-13 soft absorbent blob (fabric / soil wicking, anisotropic fibre), 14 arterial gush, 15 drip crown
#     core stain disc radius = 0.31 of the cell (the decal is sized so the core = the BPA ellipse W x L)
#   tex/T_BRB_TissueD.png  2 x 2 tissue albedo atlas (sRGB): 0 dermis / abraded skin, 1 yellow lobular fat,
#                          2 striated muscle, 3 clotted cavity + bone glints
#   tex/T_BRB_TissueN.png  same layout, linear: RG normal xy, B height, A cavity / AO
#   meshes/SM_BRB_Drop.obj        drop (prolate, 1 cm across, long axis X, centred)
#   meshes/SM_BRB_PlugEntry.obj   entry wound tube: rim radius 1 at z = 0 (+ abrasion collar), funnel to r 0.35 at z = -2.5
#   meshes/SM_BRB_PlugExit.obj    everted exit crater: ragged petals rising to z = +0.35 around a channel to z = -2.5
import math, os
import numpy as np
from PIL import Image

D = os.path.dirname(os.path.abspath(__file__))
rng = np.random.default_rng(20261127)

def vnoise(shape, scale, seed):
    r = np.random.default_rng(seed)
    h, w = shape
    gh, gw = int(h / scale) + 3, int(w / scale) + 3
    g = r.random((gh, gw))
    y = np.linspace(0, (h - 1) / scale, h)[:, None]
    x = np.linspace(0, (w - 1) / scale, w)[None, :]
    x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int)
    fx, fy = x - x0, y - y0
    fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
    a = g[y0, x0]; b = g[y0, x0 + 1]; c = g[y0 + 1, x0]; d = g[y0 + 1, x0 + 1]
    return a * (1 - fx) * (1 - fy) + b * fx * (1 - fy) + c * (1 - fx) * fy + d * fx * fy

def fbm(shape, scale, seed, oct=4):
    s, a, t = 0, 1.0, 0
    for o in range(oct):
        s = s + vnoise(shape, scale / (2 ** o), seed + o * 17) * a
        t += a; a *= 0.5
    return s / t

N = 512
yy, xx = np.mgrid[0:N, 0:N]
U = (xx + 0.5) / N - 0.5   # -0.5 .. 0.5 (U: long axis / tail toward +U)
V = (yy + 0.5) / N - 0.5
R = np.sqrt(U * U + V * V)
TH = np.arctan2(V, U)
CORE = 0.31

def smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)

def stain_from_radius(rr, soft=0.006):
    cov = 1 - smooth(-soft, soft, rr)
    return cov

def make_cell(kind, var, seed):
    n1 = fbm((N, N), 64, seed)
    n2 = fbm((N, N), 16, seed + 5)
    det = np.zeros((N, N))
    if kind == "round":
        # W5 BLOODFX: never a perfect disc. Low-frequency lobing + mid-frequency wobble + a slight random elongation, plus 0-5
        # satellite droplets thrown off the rim (a drop landing at speed always sheds some).
        ar = 1.0 + 0.10 * (n1[N // 2, N // 3] - 0.5) * 2
        rr_ = np.sqrt((U * ar) ** 2 + (V / ar) ** 2)
        edge = CORE * (1 + 0.13 * (n1 - 0.5) * 2 + 0.06 * (n2 - 0.5) * 2)
        cov = stain_from_radius(rr_ - edge, 0.005)
        for k in range(1 + var * 2):
            a = rng.uniform(0, 2 * np.pi); rr = rng.uniform(CORE + 0.06, 0.46); s_ = rng.uniform(0.006, 0.02)
            cx, cy = rr * np.cos(a), rr * np.sin(a)
            cov = np.maximum(cov, 1 - smooth(s_ * 0.7, s_, np.sqrt((U - cx) ** 2 + (V - cy) ** 2)))
    elif kind == "spines":
        # W5 BLOODFX: radiating fingers (Rayleigh-Taylor-like splash) are thin, slightly curved, tapering and often end in a bead;
        # lengths vary a lot (a few long ones), the body edge is organic, and satellites sit on the finger directions.
        ns = [6, 10, 16, 22][var]
        edge = CORE * (1 + 0.10 * (n1 - 0.5) * 2 + 0.05 * (n2 - 0.5) * 2)
        cov = stain_from_radius(R - edge, 0.005)
        ang = np.sort(rng.uniform(0, 2 * np.pi, ns))
        sp = np.zeros((N, N))
        for a_ in ang:
            l = rng.uniform(0.05, 0.19) ** 1.0 * (1.6 if rng.random() < 0.18 else 1.0)
            l = min(l, 0.19)
            w0 = rng.uniform(0.012, 0.03)
            ca, sa = np.cos(a_), np.sin(a_)
            sproj = U * ca + V * sa
            perp = -U * sa + V * ca
            t = np.clip((sproj - CORE * 0.9) / l, 0, 1)
            wave = rng.uniform(-0.018, 0.018) * np.sin(t * np.pi * rng.uniform(0.6, 1.4)) * (t > 0)
            w = w0 * (1 - t) ** 1.5 + 0.0035
            m = ((sproj > CORE * 0.88) & (sproj < CORE * 0.9 + l) & (np.abs(perp - wave) < w))
            sp = np.maximum(sp, m * (1 - 0.35 * t))
            if rng.random() < 0.55:
                tip = CORE * 0.9 + l
                bx, by = tip * ca - wave[0, 0] * 0 * sa, tip * sa
                rb = rng.uniform(0.007, 0.016)
                sp = np.maximum(sp, 1 - smooth(rb * 0.7, rb, np.sqrt((U - bx) ** 2 + (V - by) ** 2)))
        sats = np.zeros((N, N))
        for k in range(4 + var * 5):
            a_ = rng.uniform(0, 2 * np.pi); rr = rng.uniform(CORE + 0.07, 0.48); s_ = rng.uniform(0.004, 0.014)
            cx, cy = rr * np.cos(a_), rr * np.sin(a_)
            sats = np.maximum(sats, 1 - smooth(s_ * 0.7, s_, np.sqrt((U - cx) ** 2 + (V - cy) ** 2)))
        cov = np.maximum(cov, np.maximum(sp, sats))
        det = np.maximum(sp, sats)
    elif kind == "tail":
        # W5 BLOODFX: grazing impact: elongated organic body, a curved tapering tail along +U that breaks into a chain of beads
        # (exclamation mark / cast-off trail: the satellite is the last of the tail)
        cu = -0.08
        rr = np.sqrt(((U - cu) * 0.94) ** 2 + (V * 1.08) ** 2)
        edge = CORE * 0.82 * (1 + 0.10 * (n1 - 0.5) * 2 + 0.05 * (n2 - 0.5) * 2)
        cov = stain_from_radius(rr - edge, 0.005)
        t = np.clip((U - cu) / 0.42, 0, 1)
        wave = 0.02 * np.sin(t * np.pi * (1.0 + 0.5 * var))
        w = (CORE * 0.46) * (1 - t) ** 1.7 + 0.0035
        tail = ((U > cu) & (U < cu + 0.42) & (np.abs(V - wave) < w)).astype(float)
        beads = np.zeros((N, N))
        for k, (bx, br) in enumerate(((0.30, 0.012), (0.36, 0.010), (0.41 if var == 0 else 0.43, 0.014), (0.46, 0.007))):
            beads = np.maximum(beads, 1 - smooth(br * 0.7, br, np.sqrt((U - bx) ** 2 + ((V - 0.02 * np.sin(bx * 9)) * 1.3) ** 2)))
        cov = np.maximum(cov, np.maximum(tail, beads))
        det = np.maximum(tail * 0.6, beads)
    elif kind == "scallop":
        k = 14 + var * 7
        edge = CORE * (1 + 0.035 * np.sin(TH * k + n1 * 8) * (0.6 + 0.8 * n2) + 0.12 * (n1 - 0.5) * 2 + 0.07 * (n2 - 0.5) * 2)
        cov = stain_from_radius(R - edge, 0.004)
        for k_ in range(2 + var):
            a_ = rng.uniform(0, 2 * np.pi); rr = rng.uniform(CORE + 0.05, 0.45); s_ = rng.uniform(0.005, 0.016)
            cov = np.maximum(cov, 1 - smooth(s_ * 0.7, s_, np.sqrt((U - rr * np.cos(a_)) ** 2 + (V - rr * np.sin(a_)) ** 2)))
    elif kind == "soft":
        # wicking along the fibres / blades: an irregular blob with tendrils running along 3-5 random directions (capillary
        # fingers), anisotropic fibre noise, very soft edge, patchy density
        fib = fbm((N, N), 4, seed + 9, 2)
        an = np.clip(np.abs(np.sin((U * (40 + var * 15) + n1 * 2) * np.pi)), 0, 1)
        edge = CORE * (1.0 + 0.30 * (n1 - 0.5) * 2 + 0.10 * (an - 0.5) + 0.10 * (n2 - 0.5) * 2)
        cov = (1 - smooth(-0.04, 0.05, R - edge)) * (0.72 + 0.28 * fib)
        for k in range(3 + var * 2):
            a = rng.uniform(0, 2 * np.pi); l = rng.uniform(0.07, 0.16)
            d = np.angle(np.exp(1j * (TH - a)))
            t = np.clip((R - CORE * 0.8) / l, 0, 1)
            w = 0.018 * (1 - t) ** 1.2 + 0.004
            fin = ((np.abs(d) * R < w) & (R > CORE * 0.8) & (R < CORE * 0.8 + l)) * (0.8 - 0.4 * t)
            cov = np.maximum(cov, fin * (0.7 + 0.3 * fib))
        det = fib
    elif kind == "gush":
        edge = CORE * (1 + 0.28 * (fbm((N, N), 96, seed + 3) - 0.5) * 2 + 0.1 * np.sin(TH * 5 + n1 * 4))
        cov = stain_from_radius(R - np.clip(edge, 0.1, 0.48), 0.005)
    elif kind == "crown":
        edge = CORE * 0.8 * (1 + 0.04 * (n1 - 0.5))
        cov = stain_from_radius(R - edge)
        ring = np.zeros((N, N))
        for k in range(18):
            a = k / 18 * 2 * np.pi + rng.uniform(-0.1, 0.1); rr = rng.uniform(0.36, 0.45); s = rng.uniform(0.007, 0.015)
            ring = np.maximum(ring, 1 - smooth(s * 0.7, s, np.sqrt((U - rr * np.cos(a)) ** 2 + (V - rr * np.sin(a)) ** 2)))
        sp = np.zeros((N, N))
        for k in range(14):
            a = rng.uniform(0, 2 * np.pi); l = rng.uniform(0.03, 0.08)
            d = np.angle(np.exp(1j * (TH - a)))
            t = np.clip((R - edge) / l, 0, 1)
            sp = np.maximum(sp, ((np.abs(d) * R < 0.012 * (1 - t) + 0.003) & (R > edge * 0.9) & (R < edge + l)).astype(float))
        cov = np.maximum(cov, np.maximum(ring, sp))
        det = np.maximum(ring, sp)
    cov = np.clip(cov, 0, 1)
    # thickness: dome inside the core + coffee-ring rim (evaporative flow carries RBCs to the rim: Laan stage II)
    dome = np.clip(1 - (R / (CORE * 1.05)) ** 2, 0, 1) ** 0.5
    rimband = np.exp(-((R - CORE * 0.96) / 0.018) ** 2)
    thick = np.clip((0.55 * dome + 0.45 * rimband) * cov * (0.85 + 0.3 * (n2 - 0.5)), 0, 1)
    thick = np.maximum(thick, det * 0.35 * cov)
    rim = np.clip(cov - (1 - smooth(-0.02, 0.0, R - CORE * 0.93)) * 0.9, 0, 1) if kind not in ("soft",) else cov * 0.3
    return np.stack([cov, thick, rim, np.clip(det + 0.25 * n2 * cov, 0, 1)], -1)

kinds = [("round", 0), ("round", 1), ("round", 2), ("round", 3), ("spines", 0), ("spines", 1), ("spines", 2), ("spines", 3),
         ("tail", 0), ("tail", 1), ("scallop", 0), ("scallop", 1), ("soft", 0), ("soft", 1), ("gush", 0), ("crown", 0)]
atlas = np.zeros((4 * N, 4 * N, 4))
for i, (k, v) in enumerate(kinds):
    c = make_cell(k, v, 100 + i * 31)
    cx, cy = i % 4, i // 4
    atlas[cy * N:(cy + 1) * N, cx * N:(cx + 1) * N] = c
Image.fromarray((np.clip(atlas, 0, 1) * 255).astype(np.uint8), "RGBA").save(os.path.join(D, "tex", "T_BRB_StainsV2.png"))   # W5: new name (the old asset is locked by other agents' games)

# ─── tissue atlas ───────────────────────────────────────────────────────────────────────────────────────────────────
M = 512
ty, tx = np.mgrid[0:M, 0:M]
def voronoi(scale, seed):
    r = np.random.default_rng(seed)
    pts = r.random((int(scale * scale), 2)) * M
    # periodic: tile the points
    P = np.concatenate([pts + np.array([dx, dy]) * M for dx in (-1, 0, 1) for dy in (-1, 0, 1)])
    d1 = np.full((M, M), 1e9); d2 = np.full((M, M), 1e9)
    for p in P:
        d = np.sqrt((tx - p[0]) ** 2 + (ty - p[1]) ** 2)
        d2 = np.where(d < d1, d1, np.minimum(d2, d)); d1 = np.minimum(d1, d)
    return d1, d2
def tile_noise(scale, seed, oct=4):
    n = fbm((M * 2, M * 2), scale, seed, oct)
    a = n[:M, :M]; b = n[:M, M:]; c = n[M:, :M]; d = n[M:, M:]
    w = np.minimum(tx, M - tx) / (M / 2); h = np.minimum(ty, M - ty) / (M / 2)
    return a  # good enough: tiled at 1/40 of the UV with mirrored sampling in the shader is not needed for a mask texture

cells_d, cells_n = [], []
# 0 dermis / abraded skin: pink-red, fine pores + bleeding points
n = tile_noise(24, 1); n2 = tile_noise(6, 2)
col = np.stack([0.55 + 0.15 * n, 0.22 + 0.08 * n, 0.2 + 0.06 * n], -1) * (0.85 + 0.3 * n2[..., None])
pts = (tile_noise(3, 3, 2) > 0.72)
col[pts] = col[pts] * np.array([0.6, 0.25, 0.25])
h = 0.5 + 0.3 * (n - 0.5) - 0.2 * pts
cells_d.append(col); cells_n.append(h)
# 1 subcutaneous fat: yellow lobules separated by thin pinkish septa
d1, d2 = voronoi(9, 4)
edge = np.clip((d2 - d1) / 6.0, 0, 1)
n = tile_noise(20, 5)
col = np.stack([0.86 + 0.06 * n, 0.70 + 0.08 * n, 0.32 + 0.08 * n], -1)
sept = np.array([0.62, 0.30, 0.25])
col = col * edge[..., None] + sept * (1 - edge[..., None])
h = 0.35 + 0.55 * np.sqrt(edge) + 0.1 * (n - 0.5)
cells_d.append(col); cells_n.append(h)
# 2 striated skeletal muscle: dark red fibres along U with fascicle bundles
n = tile_noise(30, 6); nb = tile_noise(8, 7)
fib = 0.5 + 0.5 * np.sin((ty / M * 2 * np.pi * 70) + n * 3)
fas = 0.5 + 0.5 * np.sin((ty / M * 2 * np.pi * 9) + nb * 5)
col = np.stack([0.42 + 0.12 * fib, 0.06 + 0.03 * fib, 0.06 + 0.03 * fib], -1) * (0.75 + 0.35 * fas[..., None])
h = 0.5 + 0.25 * (fib - 0.5) + 0.2 * (fas - 0.5)
cells_d.append(col); cells_n.append(h)
# 3 clotted cavity: near-black red, wet clots, rare bone / cartilage glints
n = tile_noise(14, 8); n2 = tile_noise(40, 9)
col = np.stack([0.12 + 0.08 * n, 0.012 + 0.01 * n, 0.012 + 0.01 * n], -1)
bone = (tile_noise(5, 10, 2) > 0.8)
col[bone] = np.array([0.78, 0.70, 0.58]) * (0.8 + 0.2 * n2[bone][..., None])
h = 0.25 + 0.35 * n + 0.3 * bone
cells_d.append(col); cells_n.append(h)

D_at = np.zeros((2 * M, 2 * M, 3)); N_at = np.zeros((2 * M, 2 * M, 4))
for i in range(4):
    cx, cy = i % 2, i // 2
    D_at[cy * M:(cy + 1) * M, cx * M:(cx + 1) * M] = np.clip(cells_d[i], 0, 1)
    h = cells_n[i]
    gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * 4.0; gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * 4.0
    nx, ny = -gx, -gy; nz = np.ones_like(h); l = np.sqrt(nx * nx + ny * ny + nz * nz)
    N_at[cy * M:(cy + 1) * M, cx * M:(cx + 1) * M] = np.stack([nx / l * 0.5 + 0.5, ny / l * 0.5 + 0.5, np.clip(h, 0, 1), np.clip(0.6 + 0.4 * h, 0, 1)], -1)
srgb = np.where(D_at <= 0.0031308, D_at * 12.92, 1.055 * np.power(D_at, 1 / 2.4) - 0.055)
Image.fromarray((np.clip(srgb, 0, 1) * 255).astype(np.uint8), "RGB").save(os.path.join(D, "tex", "T_BRB_TissueD.png"))
Image.fromarray((np.clip(N_at, 0, 1) * 255).astype(np.uint8), "RGBA").save(os.path.join(D, "tex", "T_BRB_TissueN.png"))

# ─── meshes (OBJ, cm) ───────────────────────────────────────────────────────────────────────────────────────────────
def write_obj(path, verts, uvs, faces, normals=None):
    with open(path, "w") as f:
        f.write("# W4 BLOOD %s\no %s\n" % (os.path.basename(path), os.path.basename(path)[:-4]))
        for v in verts:
            f.write("v %.5f %.5f %.5f\n" % tuple(v))
        for t in uvs:
            f.write("vt %.5f %.5f\n" % tuple(t))
        if normals is not None:
            for n in normals:
                f.write("vn %.5f %.5f %.5f\n" % tuple(n))
        for fc in faces:
            if normals is not None:
                f.write("f " + " ".join("%d/%d/%d" % (i + 1, i + 1, i + 1) for i in fc) + "\n")
            else:
                f.write("f " + " ".join("%d/%d" % (i + 1, i + 1) for i in fc) + "\n")

# drop: prolate spheroid 1 cm long (X) x 0.6 cm (instance scale sets the true size), 10 x 6 segments
vs, ts, ns, fs = [], [], [], []
SEG, RING = 10, 6
for i in range(RING + 1):
    th = math.pi * i / RING
    for j in range(SEG + 1):
        ph = 2 * math.pi * j / SEG
        x, y, z = math.cos(th), math.sin(th) * math.cos(ph), math.sin(th) * math.sin(ph)
        vs.append((x * 0.5, y * 0.5, z * 0.5)); ts.append((j / SEG, i / RING)); ns.append((x, y, z))
for i in range(RING):
    for j in range(SEG):
        a = i * (SEG + 1) + j; b = a + SEG + 1
        if i > 0: fs.append((a, b, a + 1))
        if i < RING - 1: fs.append((a + 1, b, b + 1))
write_obj(os.path.join(D, "meshes", "SM_BRB_Drop.obj"), vs, ts, fs, ns)

# entry tube: abrasion collar (r 1.0 -> 1.25 flat at z 0.02), rim, funnel down to r 0.35 at z -2.5, inward-facing walls
def plug(path, exit_):
    vs, ts, fs = [], [], []
    S = 28
    if not exit_:
        rings = [(1.25, 0.02), (1.0, 0.0), (0.85, -0.25), (0.6, -0.9), (0.45, -1.7), (0.35, -2.5)]
    else:
        rings = [(1.25, 0.05), (1.05, 0.3), (0.8, 0.2), (0.55, -0.4), (0.45, -1.4), (0.35, -2.5)]
    for k, (r, z) in enumerate(rings):
        for j in range(S + 1):
            a = 2 * math.pi * j / S
            rr = r
            zz = z
            if exit_ and k <= 2:
                # ragged everted petals: tears radiating out of the crater
                pet = 0.5 + 0.5 * math.cos(a * 5 + 0.7 * math.sin(a * 3))
                rr = r * (1 + 0.35 * pet * (1 if k < 2 else 0.4)) * (1 + 0.08 * math.sin(a * 13))
                zz = z + 0.15 * pet * (1 if k < 2 else 0.5)
            vs.append((rr * math.cos(a), rr * math.sin(a), zz)); ts.append((j / S, k / (len(rings) - 1)))
    for k in range(len(rings) - 1):
        for j in range(S):
            a = k * (S + 1) + j; b = a + S + 1
            fs.append((a, a + 1, b)); fs.append((a + 1, b + 1, b))   # faces toward the axis (seen from outside / above)
    # bottom cap
    c = len(vs); vs.append((0, 0, rings[-1][1] - 0.1)); ts.append((0.5, 1.0))
    base = (len(rings) - 1) * (S + 1)
    for j in range(S):
        fs.append((base + j, base + j + 1, c))
    write_obj(path, vs, ts, fs)
plug(os.path.join(D, "meshes", "SM_BRB_PlugEntry.obj"), False)
plug(os.path.join(D, "meshes", "SM_BRB_PlugExit.obj"), True)
# linear default for runtime-bound linear textures (position map, masks, zone RT): sampler type LinearColor
lb = np.zeros((8, 8, 4), np.uint8); lb[..., 3] = 255
Image.fromarray(lb, "RGBA").save(os.path.join(D, "tex", "T_BRB_LinearBlack.png"))
print("ok")
