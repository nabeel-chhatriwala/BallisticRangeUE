# W9 MHCLOTH: per-garment bakes in the garment's own texture space (UV1 = "UVTex", UE v down) from the bl_extract.py dump.
#   python -I bake_garment.py <geo dir> <ue_assets_human2/tex> <out dir> <out garments.json> [garment ...]
# Per garment three textures:
#   T_BRHC_<g>_C.png  macro colour (sRGB): the garment's ORIGINAL diffuse (prints, pockets, fades, seams layout) x its AO,
#                     low-passed so the painted micro detail goes (the scanned fabric replaces it), dilated into the gutters
#   T_BRHC_<g>_K.png  construction (linear): RG = tangent normal XY (DirectX, UV1 frame: X = +u, Y = +v down) of the seams /
#                     topstitching / hems / rib bands / buttons / fold wrinkles + the garment's original normal map;
#                     B = 0.5 + cavity(-) / ridge(+) (dirt collects in cavities, abrasion on ridges); A = thread (stitch) mask
#   T_BRHC_<g>_I.png  islands (linear, 1024): R = log2 of the island's measured UV1 texel density (cm of garment per UV unit,
#                     (log2(cm) - 4) / 5), G = fabric layer 1 weight (layer 0 = main fabric, layer 1 = second fabric)
# Seams = UV1 discontinuities of the welded mesh (sewn pattern-piece joins); hems = open 3D boundaries (cuffs, collar,
# waist, leg openings, shoe openings). Folds: the LOOK geometric creases (high-pass of the mesh against its Laplacian
# smoothing, so the normal-map folds sit exactly on the geometric ones) + procedural compression folds at elbows, knees,
# crotch (jeans whiskers), armpits and waist from the skeleton joints (needed for the wave-4 set, which has no creases).
import sys, os, json, math, time
import numpy as np
from PIL import Image
from scipy import ndimage
from scipy.spatial import cKDTree

GEO, TEXIN, OUT, OJ = sys.argv[1:5]
ONLY = sys.argv[5:]
os.makedirs(OUT, exist_ok=True)
H2 = "/mnt/c/Users/confido_employee/ue_assets_human2"; H1 = "/mnt/c/Users/confido_employee/ue_assets_human"

# stitch / hem construction per fabric (cm). topstitch: distances of stitch rows from the seam line; hem: (width, rows)
STYLE = {
    "Denim":   {"seam_rows": [0.22, 0.85], "hem": (1.6, [1.3]), "stitch": 0.32, "thread_w": 0.07, "ridge": 0.05, "thread": [0.78, 0.52, 0.22, 1.0]},
    "Jersey":  {"seam_rows": [], "hem": (2.0, [1.25, 1.85]), "stitch": 0.28, "thread_w": 0.05, "ridge": 0.03, "thread": [1.0, 1.0, 1.0, 0.0], "neck_rib": 1.6},
    "Pique":   {"seam_rows": [], "hem": (2.5, [2.25]), "stitch": 0.28, "thread_w": 0.05, "ridge": 0.035, "thread": [1.0, 1.0, 1.0, 0.0], "neck_rib": 0.0},
    "Canvas":  {"seam_rows": [0.25, 0.9], "hem": (2.0, [1.7]), "stitch": 0.3, "thread_w": 0.07, "ridge": 0.05, "thread": [0.85, 0.85, 0.8, 0.0]},
    "Suiting": {"seam_rows": [], "hem": (0.0, []), "stitch": 0.25, "thread_w": 0.04, "ridge": 0.035, "thread": [1.0, 1.0, 1.0, 0.0], "pressed": True},
    "WoolRib": {"seam_rows": [], "hem": (0.0, []), "stitch": 0.4, "thread_w": 0.06, "ridge": 0.06, "thread": [1.0, 1.0, 1.0, 0.0]},
    "Leather": {"seam_rows": [0.2, 0.45], "hem": (0.6, [0.35]), "stitch": 0.35, "thread_w": 0.06, "ridge": 0.04, "thread": [0.9, 0.9, 0.85, 0.0]},
    "LeatherWorn": {"seam_rows": [0.2, 0.45], "hem": (0.6, [0.35]), "stitch": 0.4, "thread_w": 0.07, "ridge": 0.05, "thread": [0.8, 0.75, 0.6, 0.0]},
    "Suede":   {"seam_rows": [0.2, 0.45], "hem": (0.6, [0.35]), "stitch": 0.35, "thread_w": 0.06, "ridge": 0.04, "thread": [0.95, 0.95, 0.9, 0.0]},
    "Rubber":  {"seam_rows": [], "hem": (0.0, []), "stitch": 0.3, "thread_w": 0.0, "ridge": 0.0, "thread": [1, 1, 1, 0.0]},
}

# garment: variant geometry, slot, original maps, layers [layer0, layer1], region rule, macro low-pass (texels), extras
G = {
    "casualsuit06": {"v": "m01h", "slot": "cloth_malecasualsuit06", "D": "T_male_casualsuit06_D.png", "N": "T_male_casualsuit06_N.png", "AO": "T_male_casualsuit06_AO.png",
                     "res": 2048, "layers": ["Jersey", "Denim"], "region": "below_pelvis", "sigma": 1.3, "extras": []},
    "casualsuit05": {"v": "m02", "slot": "cloth_malecasualsuit05", "D": "T_male_casualsuit05_D.png", "N": "T_male_casualsuit05_N.png", "AO": "T_male_casualsuit05_AO.png",
                     "res": 2048, "layers": ["Canvas", "Denim"], "region": "below_pelvis", "sigma": 1.2, "extras": []},
    "worksuit01":   {"v": "m03", "slot": "cloth_maleworksuit01", "D": "T_male_worksuit01_D.png", "N": "T_male_worksuit01_N.png", "AO": "T_male_worksuit01_AO.png",
                     "res": 2048, "layers": ["Denim", "Jersey"], "region": "bright", "sigma": 1.3, "extras": []},
    "tshirt_f":     {"v": "f01h", "slot": "cloth_joepalcrudetshirtfemale", "D": "T_joepal_crude_t_shirt_female_D.png", "N": None, "AO": None,
                     "res": 1024, "layers": ["Jersey"], "region": None, "sigma": 1.0, "extras": []},
    "polo":         {"v": "m04h", "slot": "cloth_namuhekammalepoloshirt", "D": "T_namuhekam_male_polo_shirt_D.png", "N": None, "AO": None,
                     "res": 2048, "layers": ["Pique"], "region": None, "sigma": 3.0, "extras": ["polo_buttons"]},
    "cargo":        {"v": "m04h", "slot": "cloth_cortucargopants", "D": "T_cortu_cargo_pants_D.png", "N": "T_cortu_cargo_pants_N.png", "AO": None,
                     "res": 2048, "layers": ["Canvas"], "region": None, "sigma": 1.5, "extras": []},
    "woolpants":    {"v": "f01h", "slot": "cloth_toigowoolpants", "D": "T_toigo_wool_pants_D.png", "N": None, "AO": None,
                     "res": 2048, "layers": ["Suiting"], "region": None, "sigma": 2.0, "extras": []},
    "sweater":      {"v": "f02", "slot": "cloth_toigofishermansweater", "D": "T_toigo_fisherman_sweater_D.png", "N": None, "AO": None,
                     "res": 1024, "layers": ["WoolRib"], "region": None, "sigma": 5.0, "extras": []},
    "shoes05":      {"v": "m01h", "slot": "cloth_shoes05", "D": "T_shoes05_D.png", "N": None, "AO": None,
                     "res": 1024, "layers": ["Leather", "Rubber"], "region": "sole", "sigma": 0.8, "extras": []},
    "shoes06":      {"v": "f01h", "slot": "cloth_shoes06", "D": "T_shoes06_D.png", "N": None, "AO": None,
                     "res": 1024, "layers": ["Leather", "Rubber"], "region": "sole", "sigma": 0.8, "extras": []},
    "shoes03":      {"v": "m04h", "slot": "cloth_shoes03", "D": "T_shoes03_D.png", "N": None, "AO": None,
                     "res": 1024, "layers": ["Leather", "Rubber"], "region": "sole", "sigma": 0.8, "extras": []},
    "shoes02":      {"v": "m03", "slot": "cloth_shoes02", "D": "T_shoes02_D.png", "N": None, "AO": None,
                     "res": 1024, "layers": ["LeatherWorn", "Rubber"], "region": "sole", "sigma": 0.8, "extras": []},
    "bootsm":       {"v": "f03h", "slot": "cloth_toigoanklebootsmale", "D": "T_toigo_ankle_boots_male_D.png", "N": "T_toigo_ankle_boots_male_N.png", "AO": None,
                     "res": 1024, "layers": ["Suede", "Rubber"], "region": "sole", "sigma": 1.5, "extras": []},
    "bootsf":       {"v": "f02", "slot": "cloth_toigoanklebootsfemale", "D": "T_toigo_ankle_boots_female_D.png", "N": "T_toigo_ankle_boots_female_N.png", "AO": None,
                     "res": 1024, "layers": ["Suede", "Rubber"], "region": "sole", "sigma": 1.5, "extras": []},
}


def log(*a):
    print("MHCLOTH", *a, flush=True)


def srgb2lin(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def lin2srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)


def loadimg(name, R, mode):
    if not name:
        return None
    im = Image.open(os.path.join(TEXIN, name)).convert(mode)
    if im.size != (R, R):
        im = im.resize((R, R), Image.LANCZOS)
    return np.asarray(im, np.float32) / 255.0


def joints_geo(v):
    src = H2 if v.endswith("h") else H1
    j = json.load(open(os.path.join(src, v, "manifest.json")))["joints_ue_cm"]
    return {k: np.array([x[0], -x[1], x[2]], np.float64) for k, x in j.items()}   # UE -> FBX/Blender axes (front = -Y)


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def bake(gname, g):
    t0 = time.time()
    R = g["res"]
    d = np.load(os.path.join(GEO, g["v"] + ".npz"))
    slots = list(d["slots"])
    si = slots.index(g["slot"])
    m = d["tslot"] == si
    P0, N0 = d["P"], d["N"]
    tri0 = d["tri"][m]
    uv = d["tuv1"][m].astype(np.float64).copy()
    uv[..., 1] = 1.0 - uv[..., 1]                        # UE texture space (v down)
    # weld by position (sections were cut from one mesh: duplicates at the cut loops)
    key = np.round(P0 / 0.002).astype(np.int64)
    _, wid, inv = np.unique(key, axis=0, return_index=True, return_inverse=True)
    inv = inv.ravel()
    tri = inv[tri0]
    used, tri = np.unique(tri, return_inverse=True)
    tri = tri.reshape(-1, 3)
    P = P0[wid[used]]; Nv = N0[wid[used]]
    T = len(tri)
    # ---- edges: boundary (hem) / UV seam / interior
    E = {}
    for t in range(T):
        for k in range(3):
            a, b = tri[t, k], tri[t, (k + 1) % 3]
            E.setdefault((min(a, b), max(a, b)), []).append((t, k))
    uvkey = lambda p: (round(p[0] * 65536), round(p[1] * 65536))
    parent = np.arange(T)

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]; x = parent[x]
        return x
    hem_he, seam_he = [], []
    for (a, b), L in E.items():
        if len(L) == 1:
            hem_he.append(L[0]); continue
        if len(L) != 2:
            continue
        (t1, k1), (t2, k2) = L
        # endpoints in each triangle's UVs
        def ends(t, k):
            pa, pb = uv[t, k], uv[t, (k + 1) % 3]
            va, vb = tri[t, k], tri[t, (k + 1) % 3]
            return {va: uvkey(pa), vb: uvkey(pb)}
        e1, e2 = ends(t1, k1), ends(t2, k2)
        if all(abs(e1[x][0] - e2[x][0]) <= 2 and abs(e1[x][1] - e2[x][1]) <= 2 for x in e1):
            r1, r2 = find(t1), find(t2)
            if r1 != r2:
                parent[r1] = r2
        else:
            seam_he.append((t1, k1)); seam_he.append((t2, k2))
    isl = np.array([find(t) for t in range(T)])
    _, isl = np.unique(isl, return_inverse=True)
    NI = isl.max() + 1
    # ---- per-island density + centroid
    a3 = np.cross(P[tri[:, 1]] - P[tri[:, 0]], P[tri[:, 2]] - P[tri[:, 0]])
    A3 = 0.5 * np.linalg.norm(a3, axis=1)
    fn = a3 / np.maximum(np.linalg.norm(a3, axis=1, keepdims=True), 1e-9)
    e1 = uv[:, 1] - uv[:, 0]; e2 = uv[:, 2] - uv[:, 0]
    Auv = 0.5 * np.abs(e1[:, 0] * e2[:, 1] - e1[:, 1] * e2[:, 0])
    cen = P[tri].mean(1)
    icm = np.zeros(NI); izc = np.zeros(NI); ian = np.zeros((NI, 3)); iarea = np.zeros(NI)
    for i in range(NI):
        q = isl == i
        icm[i] = math.sqrt(A3[q].sum() / max(Auv[q].sum(), 1e-12))
        w = A3[q] / max(A3[q].sum(), 1e-12)
        izc[i] = (cen[q, 2] * w).sum(); ian[i] = (fn[q] * w[:, None]).sum(0); iarea[i] = A3[q].sum()
    ok_ = np.isfinite(icm) & (icm > 1.0)
    icm[~ok_] = np.median(icm[ok_]) if ok_.any() else 100.0    # zero-UV-area slivers
    J = joints_geo(g["v"])
    # ---- rasterize (texel centres) : triangle id + barycentrics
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
        if not ins.any():
            continue
        yy = (ys[ins] - 0.5).astype(int); xx = (xs[ins] - 0.5).astype(int)
        TID[yy, xx] = t
        BA[yy, xx] = np.stack([l1[ins], l2[ins], l3[ins]], 1)
    filled = TID >= 0
    # tiny triangles that hit no texel centre: stamp their centroid so thin islands are not lost
    tt = np.where(filled, TID, 0)
    ISL = np.where(filled, isl[tt], -1)
    POS = (P[tri[tt]] * BA[..., None]).sum(2)
    NRM = (Nv[tri[tt]] * BA[..., None]).sum(2)
    NRM /= np.maximum(np.linalg.norm(NRM, axis=2, keepdims=True), 1e-9)
    cmt = np.where(filled, icm[np.maximum(ISL, 0)] / R, 1.0)          # cm per texel
    log("%s: %d tris, %d islands, %d seam / %d hem half-edges, filled %.1f %% (%.1f s)" % (gname, T, NI, len(seam_he), len(hem_he), 100 * filled.mean(), time.time() - t0))
    # ---- edge samples per island with arc length along chains (cm)
    def samples(hes, minlen, thin=None):
        out = {}
        if not hes:
            return out
        by = {}
        for (t, k) in hes:
            by.setdefault(isl[t], []).append((t, k))
        for i, L in by.items():
            # chain the edges by shared UV endpoints
            adj = {}
            segs = []
            seg_he = []
            for (t, k) in L:
                pa, pb = uv[t, k] * R, uv[t, (k + 1) % 3] * R
                la = np.linalg.norm(P[tri[t, k]] - P[tri[t, (k + 1) % 3]])
                si_ = len(segs); segs.append((pa, pb, la)); seg_he.append((t, k))
                for q in (uvkey(pa / R), uvkey(pb / R)):
                    adj.setdefault(q, []).append(si_)
            seen = np.zeros(len(segs), bool)
            pts, ss = [], []
            for s0 in range(len(segs)):
                if seen[s0]:
                    continue
                # walk forward from s0 (chain order), accumulating arc length
                chain = [s0]; seen[s0] = True
                cur = segs[s0][1]
                while True:
                    nx = [s for s in adj.get(uvkey(cur / R), []) if not seen[s]]
                    if not nx:
                        break
                    s = nx[0]; seen[s] = True
                    pa, pb, la = segs[s]
                    if uvkey(pa / R) != uvkey(cur / R):
                        segs[s] = (pb, pa, la)
                    chain.append(s); cur = segs[s][1]
                # real hems / seams are long (sleeve ~30 cm, neck ~40, waist ~80; seams > 5 cm): short open loops are mesh slits /
                # holes of the MakeHuman garment (e.g. at the navel of the female tee), not sewn edges
                if sum(segs[s][2] for s in chain) < minlen:
                    continue
                closed = uvkey(segs[chain[0]][0] / R) == uvkey(segs[chain[-1]][1] / R)
                if thin is not None or (closed and len(chain) > 2):
                    # a thin closed loop (second 3D extent < 2.5 cm) is a slit / hole in the MakeHuman mesh, never a hem opening
                    q = np.array([P[tri[t3, k3]] for (t3, k3) in [seg_he[x] for x in chain]])
                    if len(q) >= 3:
                        sv = np.linalg.svd(q - q.mean(0), compute_uv=False) / np.sqrt(len(q))
                        if sv[1] * 4.0 < (thin or 2.5):
                            continue
                acc = 0.0
                for s in chain:
                    pa, pb, la = segs[s]
                    n = max(2, int(np.linalg.norm(pb - pa) / 0.35) + 1)
                    f = np.linspace(0, 1, n)
                    pts.append(pa[None] + (pb - pa)[None] * f[:, None]); ss.append(acc + la * f)
                    acc += la
            if pts:
                out[i] = (np.concatenate(pts), np.concatenate(ss))
        return out
    S_seam, S_hem = samples(seam_he, 5.0), samples(hem_he, 14.0 if g["layers"][0] not in ("Leather", "LeatherWorn", "Suede") else 6.0, thin=2.5)
    yy, xx = np.nonzero(filled)
    tc = np.stack([xx + 0.5, yy + 0.5], 1)
    BIG = 1e3
    dseam = np.full((R, R), BIG, np.float32); sseam = np.zeros((R, R), np.float32)
    dhem = np.full((R, R), BIG, np.float32); shem = np.zeros((R, R), np.float32)
    isl_f = ISL[yy, xx]
    for SS, dd, sv in ((S_seam, dseam, sseam), (S_hem, dhem, shem)):
        for i, (pts, s) in SS.items():
            q = isl_f == i
            if not q.any():
                continue
            kd = cKDTree(pts)
            dist, j = kd.query(tc[q], distance_upper_bound=4.0 / (icm[i] / R))
            ok = np.isfinite(dist)
            Y, X = yy[q][ok], xx[q][ok]
            dd[Y, X] = dist[ok] * icm[i] / R
            sv[Y, X] = s[j[ok]]
    # ---- region (fabric layer 1 weight) per island / texel
    lay = g["layers"]; reg = np.zeros((R, R), np.float32)
    rule = g.get("region")
    if rule == "below_pelvis":
        zt = J["pelvis"][2] + 3.0
        r_isl = (izc < zt).astype(np.float32)
        reg = np.where(filled, r_isl[np.maximum(ISL, 0)], 0)
    elif rule == "sole":
        zmin = P[:, 2].min()
        reg = np.where(filled & ((POS[..., 2] < zmin + 2.2) | (NRM[..., 2] < -0.55)), 1.0, 0.0).astype(np.float32)
    elif rule == "bright":
        D0 = loadimg(g["D"], R, "RGB")
        lum = srgb2lin(D0).mean(2)
        r_isl = np.zeros(NI, np.float32)
        for i in range(NI):
            q = ISL == i
            if q.any():
                r_isl[i] = 1.0 if np.median(lum[q]) > 0.45 else 0.0
        reg = np.where(filled, r_isl[np.maximum(ISL, 0)], 0)
    styleA, styleB = STYLE[lay[0]], STYLE[lay[-1]]
    def st(key):
        a, b = styleA[key], styleB[key]
        return a, b
    # ---- height field (cm) + thread mask
    h = np.zeros((R, R), np.float32); thr = np.zeros((R, R), np.float32)
    hw = 0.5 * cmt   # half a texel in cm: anti-aliasing width
    def line(dist, c, w):
        return 1.0 - smoothstep(w * 0.5, w * 0.5 + np.maximum(hw, 0.02), np.abs(dist - c))
    for li, sty in enumerate([styleA, styleB] if len(lay) > 1 else [styleA]):
        wsel = (reg if li == 1 else (1 - reg)) * filled
        if sty["ridge"] <= 0:
            continue
        # sewn seam: the seam line sinks, the seam allowance underneath lifts a ridge on each side
        ds = dseam
        hs = -sty["ridge"] * 0.8 * (1 - smoothstep(0.0, 0.08, ds)) + sty["ridge"] * smoothstep(0.05, 0.25, ds) * (1 - smoothstep(0.6, 1.1, ds))
        if sty.get("pressed"):
            hs = -sty["ridge"] * (1 - smoothstep(0.0, 0.12, ds)) + 0.5 * sty["ridge"] * smoothstep(0.1, 0.4, ds) * (1 - smoothstep(0.7, 1.3, ds))
        th = np.zeros_like(h)
        dash = smoothstep(0.08, 0.16, np.mod(sseam / sty["stitch"], 1.0)) * (1 - smoothstep(0.78, 0.9, np.mod(sseam / sty["stitch"], 1.0)))
        for r in sty["seam_rows"]:
            th = np.maximum(th, line(ds, r, sty["thread_w"]) * dash)
            hs -= 0.6 * sty["ridge"] * line(ds, r, sty["thread_w"] * 2.2) * (1 - dash)   # the needle holes pull the fabric in
        # hems: fold-over band (double thickness), rolled edge, cover / top stitch rows
        w_hem, rows = sty["hem"]
        dh = dhem
        hh = np.zeros_like(h); thh = np.zeros_like(h)
        dashh = smoothstep(0.08, 0.16, np.mod(shem / sty["stitch"], 1.0)) * (1 - smoothstep(0.78, 0.9, np.mod(shem / sty["stitch"], 1.0)))
        if w_hem > 0:
            hh = 0.045 * (1 - smoothstep(w_hem - 0.1, w_hem + 0.15, dh)) - 0.05 * (1 - smoothstep(0.0, 0.18, dh)) ** 2
            for r in rows:
                thh = np.maximum(thh, line(dh, r, sty["thread_w"]) * dashh)
                hh -= 0.025 * line(dh, r, sty["thread_w"] * 2.2) * (1 - dashh)
        else:
            hh = -0.04 * (1 - smoothstep(0.0, 0.2, dh)) ** 2
        # neckline rib band (t-shirts): ribs across the band (along the edge), band seam + cover stitch
        if sty.get("neck_rib"):
            neckz = J["neck_01"][2] - 14.0
            nb = (POS[..., 2] > neckz) & (dh < sty["neck_rib"] + 0.4)
            rib = 0.018 * np.cos(2 * np.pi * shem / 0.24) * (1 - smoothstep(sty["neck_rib"] - 0.1, sty["neck_rib"] + 0.1, dh))
            hh = np.where(nb, hh * 0.3 + rib + 0.02 * line(dh, sty["neck_rib"] + 0.1, 0.1), hh)
            thh = np.where(nb, np.maximum(line(dh, sty["neck_rib"] + 0.25, sty["thread_w"]) * dashh, 0) , thh)
        h += wsel * (hs + hh)
        thr = np.maximum(thr, wsel * np.maximum(th, thh))
    h += 0.02 * thr   # the thread sits on top
    # ---- folds: (a) the LOOK geometric creases, high-passed and sharpened; (b) procedural compression folds at the joints
    nbr = [[] for _ in range(len(P))]
    for a_, b_, c_ in tri:
        nbr[a_] += [b_, c_]; nbr[b_] += [a_, c_]; nbr[c_] += [a_, b_]
    ptr = np.zeros(len(P) + 1, np.int64); ptr[1:] = np.cumsum([len(x) for x in nbr]); idx = np.concatenate([np.array(x, np.int64) for x in nbr])
    cnt = np.maximum(np.diff(ptr), 1)
    Ps = P.copy()
    for _ in range(40):
        Ps = 0.5 * Ps + 0.5 * np.add.reduceat(Ps[idx], ptr[:-1], axis=0) / cnt[:, None]
    hgeo_v = ((P - Ps) * Nv).sum(1)
    hgeo_v = np.clip(hgeo_v - np.median(hgeo_v), -1.0, 1.0)
    HG = np.where(filled, (hgeo_v[tri[tt]] * BA).sum(2), 0).astype(np.float32)
    # crease mask = where the geometry actually has creases (LOOK's joints)
    hp = HG - ndimage.gaussian_filter(HG, 6)
    hf = np.zeros((R, R), np.float32)
    rng = np.random.default_rng(abs(hash(gname)) % (2 ** 31))
    noise = ndimage.gaussian_filter(rng.standard_normal((R // 8, R // 8)).astype(np.float32), 1.5)
    noise = np.asarray(Image.fromarray(noise).resize((R, R), Image.BICUBIC)) / max(noise.std(), 1e-6)
    noise2 = ndimage.gaussian_filter(rng.standard_normal((R // 4, R // 4)).astype(np.float32), 1.2)
    noise2 = np.asarray(Image.fromarray(noise2).resize((R, R), Image.BICUBIC)) / max(noise2.std(), 1e-6)
    soft_layer = lay[0] not in ("Leather", "LeatherWorn", "Rubber", "Suede")
    if soft_layer:
        # geometric creases: high-passed and CLAMPED (a deep local dent such as the navel under a draped tee must not turn into a
        # slit-like groove); the LOOK creases themselves are shallow (3.5 mm) so they pass unchanged
        hpc = np.clip(hp, -0.08, 0.08)
        crease_amp = np.clip(np.abs(ndimage.gaussian_filter(hpc, 3)) / 0.08, 0, 1)
        hf += 0.5 * hpc + 0.02 * crease_amp * np.sign(hpc) * (np.abs(np.sin(np.pi * hpc / 0.1)) ** 0.5)
        # procedural folds: (joint, axis child, inner-side direction (geo), radius cm, period cm, amplitude cm, along-axis offset)
        fwd = np.array([0, -1.0, 0])
        specs = []
        for s_ in ("l", "r"):
            specs += [("lowerarm_" + s_, "hand_" + s_, fwd, 9.0, 2.6, 0.10, 0.0),      # elbow crease (antecubital)
                      ("calf_" + s_, "foot_" + s_, -fwd, 9.0, 2.8, 0.10, 0.0),         # back of the knee (honeycombs)
                      ("calf_" + s_, "foot_" + s_, fwd, 7.0, 3.4, 0.05, -2.0),         # front of the knee (stretch)
                      ("thigh_" + s_, "calf_" + s_, fwd, 11.0, 2.4, 0.08, 8.0),        # crotch / hip front (whiskers)
                      ("upperarm_" + s_, "lowerarm_" + s_, np.array([0, 0, -1.0]), 8.0, 2.2, 0.07, 3.0)]   # armpit
        specs += [("spine_01", "spine_03", np.array([0, 1.0, 0]), 12.0, 3.0, 0.05, 2.0)]                     # lower back / waist
        geo_scale = 0.5 if g["v"].endswith("h") else 1.0   # BRHuman2 already has geometric creases there
        for jn, cn, inner, rad, per, amp, off in specs:
            if jn not in J or cn not in J:
                continue
            c0 = J[jn]; ax = J[cn] - c0; ax /= np.linalg.norm(ax)
            rel = POS - c0
            al = (rel * ax).sum(2) - off
            radial = rel - al[..., None] * ax - off * ax
            rr = np.linalg.norm(radial, axis=2)
            inn = inner - (inner @ ax) * ax; inn /= max(np.linalg.norm(inn), 1e-6)
            side = (radial * inn).sum(2) / np.maximum(rr, 1e-6)
            wgt = np.exp(-(al / rad) ** 2) * np.exp(-(np.maximum(rr - 14.0, 0) / 4.0) ** 2) * smoothstep(-0.2, 0.7, side)
            phase = al / per + 0.35 * noise + 0.15 * noise2 + 0.15 * np.sin(np.arctan2((radial * np.cross(ax, inn)).sum(2), (radial * inn).sum(2)) * 2.0)
            ridge = 1.0 - np.abs(np.sin(np.pi * phase)) ** 0.6          # sharp valleys, round ridges (compression folds)
            hf += geo_scale * amp * wgt * (ridge - 0.5) * filled
    else:
        hf += 0.3 * hp
        # shoe creases over the toe flex line (ball of the foot)
        for s_ in ("l", "r"):
            if "ball_" + s_ in J:
                c0 = J["ball_" + s_]
                rel = POS - c0
                wgt = np.exp(-((rel[..., 1]) / 2.5) ** 2) * np.exp(-(np.maximum(np.abs(rel[..., 0]) - 4, 0) / 2.0) ** 2) * (POS[..., 2] > P[:, 2].min() + 2.5)
                phase = rel[..., 0] / 1.1 + 0.4 * noise
                hf += 0.03 * wgt * (np.abs(np.sin(np.pi * phase)) - 0.5) * filled
    h += hf
    # ---- extras: buttons / rivets (height + macro colour)
    macro_add = []
    def disc(center, radius, col, dome, holes):
        dd = np.linalg.norm(POS - center, axis=2)
        front = (NRM[..., 1] < -0.3)
        q = filled & front & (dd < radius * 1.6)
        prof = np.where(dd < radius, dome * np.sqrt(np.clip(1 - (dd / radius) ** 2, 0, 1)) + 0.04, 0.0)
        rim = 0.02 * line(dd, radius * 0.82, 0.06)
        hole = np.zeros_like(dd)
        if holes:
            for ang in (0.785, 2.356, 3.927, 5.498):
                hc = center + np.array([math.cos(ang), 0, math.sin(ang)]) * radius * 0.3
                hole = np.maximum(hole, 1 - smoothstep(0.05, 0.09, np.linalg.norm(POS - hc, axis=2)))
        hb = np.where(q, prof + rim - 0.05 * hole, 0)
        macro_add.append((np.where(q, 1 - smoothstep(radius - hw * 2, radius, dd), 0).astype(np.float32), col))
        return hb
    for ex in g.get("extras", []):
        fr = P[:, 1].min()
        if ex == "polo_buttons":
            for dz in (5.5, 9.5):
                z = J["neck_01"][2] - dz
                cand = P[(np.abs(P[:, 0]) < 1.0) & (np.abs(P[:, 2] - z) < 1.0)]
                if len(cand):
                    c = cand[np.argmin(cand[:, 1])]
                    h += disc(c + np.array([0, -0.05, 0]), 0.55, np.array([0.55, 0.5, 0.42]), 0.12, True)
        if ex == "jeans_button":
            z = J["pelvis"][2] + 1.5
            cand = P[(np.abs(P[:, 0]) < 1.5) & (np.abs(P[:, 2] - z) < 2.5)]
            if len(cand):
                c = cand[np.argmin(cand[:, 1])]
                h += disc(c + np.array([0, -0.05, 0]), 0.8, np.array([0.42, 0.35, 0.25]), 0.15, False)
    # ---- height -> normal (UV1 tangent frame, DirectX), merge the garment's own normal map (MakeHuman: OpenGL -> flip G)
    # (fill the gutters with the nearest garment texel first: no false slope at the island borders)
    _, (iy, ix) = ndimage.distance_transform_edt(~filled, return_indices=True)
    h = h[iy, ix]; cmt = cmt[iy, ix]
    hgy, hgx = np.gradient(h)
    dx = hgx / cmt; dy = hgy / cmt
    n = np.dstack([-dx, -dy, np.ones_like(dx)])
    n /= np.linalg.norm(n, axis=2, keepdims=True)
    N0i = loadimg(g.get("N"), R, "RGB")
    if N0i is not None:
        no = N0i * 2 - 1
        no[..., 1] *= -1.0
        no[..., 2] = np.maximum(no[..., 2], 0.2)
        n = np.dstack([n[..., 0] * no[..., 2] + no[..., 0], n[..., 1] * no[..., 2] + no[..., 1], n[..., 2] * no[..., 2]])
        n /= np.linalg.norm(n, axis=2, keepdims=True)
    cav = h - ndimage.gaussian_filter(h, 4.0)
    B = np.clip(0.5 + cav / 0.06 * 0.5, 0, 1)
    # ---- macro colour: original diffuse (linear) x AO, low-pass, dilate
    D0 = srgb2lin(loadimg(g["D"], R, "RGB"))
    AO0 = loadimg(g.get("AO"), R, "L")
    if AO0 is not None:
        D0 = D0 * (0.2 + 0.8 * AO0[..., None])
    for msk, col in macro_add:
        D0 = D0 * (1 - msk[..., None]) + col[None, None, :] * msk[..., None]
    sig = g["sigma"]
    # masked low-pass (normalised convolution) so the black background does not bleed into the garment
    wf = filled.astype(np.float32)
    num = np.stack([ndimage.gaussian_filter(D0[..., k] * wf, sig) for k in range(3)], 2)
    den = ndimage.gaussian_filter(wf, sig)[..., None]
    C = np.where(den > 1e-3, num / np.maximum(den, 1e-6), D0)
    # dilate everything into the gutters (nearest garment texel) -> no dark seams at lower mips
    C = C[iy, ix]; n = n[iy, ix]; B = B[iy, ix]; thr = thr[iy, ix]; reg = reg[iy, ix]
    code = np.clip((np.log2(np.maximum(cmt * R, 1.0)) - 4.0) / 5.0, 0, 1)
    Image.fromarray((lin2srgb(C) * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(OUT, "T_BRHC_%s_C.png" % gname))
    K = np.dstack([n[..., 0] * 0.5 + 0.5, n[..., 1] * 0.5 + 0.5, B, np.clip(thr, 0, 1)])
    Image.fromarray((np.clip(K, 0, 1) * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(OUT, "T_BRHC_%s_K.png" % gname))
    # B: grime / wear mottling, a 3D value-noise field over the bind-pose surface (continuous across seams), 4 + 12 cm features,
    # biased toward the lower legs / hems (dirt from the ground) and rank-equalised to 0..1 (the shader thresholds it per human)
    lo = P.min(0) - 5.0
    gs = 2.0
    shp = tuple(int(x) for x in np.ceil((P.max(0) + 5.0 - lo) / gs)) 
    rng3 = np.random.default_rng(1234)
    n1 = ndimage.gaussian_filter(rng3.standard_normal(shp).astype(np.float32), 1.0)
    n2 = ndimage.gaussian_filter(rng3.standard_normal(shp).astype(np.float32), 3.0)
    n1 /= max(n1.std(), 1e-6); n2 /= max(n2.std(), 1e-6)
    crd = ((POS - lo) / gs).reshape(-1, 3).T
    mv = 0.55 * ndimage.map_coordinates(n1, crd, order=1, mode="nearest") + 0.45 * ndimage.map_coordinates(n2, crd, order=1, mode="nearest")
    mv = mv.reshape(R, R)
    zf = POS[..., 2] - P[:, 2].min()
    mv = mv + 0.9 * smoothstep(55.0, 5.0, zf)
    fl = filled
    rk = np.zeros((R, R), np.float32)
    order = np.argsort(mv[fl])
    tmp = np.empty(order.size, np.float32); tmp[order] = np.linspace(0, 1, order.size, dtype=np.float32)
    rk[fl] = tmp
    rk = rk[iy, ix]
    I = np.dstack([code, reg, rk])
    Image.fromarray((np.clip(I, 0, 1) * 255 + 0.5).astype(np.uint8), "RGB").resize((1024, 1024), Image.NEAREST).save(os.path.join(OUT, "T_BRHC_%s_I.png" % gname))
    stats = {"variant_geometry": g["v"], "slot": g["slot"], "res": R, "layers": lay, "islands": int(NI),
             "seam_half_edges": len(seam_he), "hem_half_edges": len(hem_he), "filled_pct": round(100 * float(filled.mean()), 2),
             "cm_per_uv_islands": {"min": round(float(icm.min()), 1), "median": round(float(np.median(icm)), 1), "max": round(float(icm.max()), 1)},
             "layer1_area_pct": round(100 * float((reg * filled).sum() / max(filled.sum(), 1)), 1),
             "thread": [STYLE[l]["thread"] for l in lay], "sigma_texels": sig,
             "cm_per_uv_layer": [round(float(np.median(icm[[i for i in range(NI) if ((reg * filled)[ISL == i].mean() if (ISL == i).any() else 0) < 0.5]])) if NI else 0, 1)]}
    log("%s done in %.1f s: islands cm/UV %s, layer1 %.1f %%" % (gname, time.time() - t0, stats["cm_per_uv_islands"], stats["layer1_area_pct"]))
    return stats


res = {}
if os.path.exists(OJ):
    res = json.load(open(OJ))
for gname, g in G.items():
    if ONLY and gname not in ONLY:
        continue
    res[gname] = bake(gname, g)
json.dump(res, open(OJ, "w"), indent=1)
