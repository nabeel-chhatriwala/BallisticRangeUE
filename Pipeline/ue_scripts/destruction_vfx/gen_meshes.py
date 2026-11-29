# W2 VFX: procedural debris meshes for the mesh-particle tier (OBJ, flat-shaded facets, max extent = 10 cm).
#   chip_*    angular spall chips (concrete / stone / brick / ceramic): a flattened box clipped by random fracture planes
#   splinter_* wood splinters: tapered, twisted, jagged-ended prisms
#   shard_*   glass shards: thin sharp convex slabs (3-5 sides)
#   flake_*   paint / paper / leaf flakes: thin curled irregular plates
#   clod_*    dirt clods: lumpy rounded noise spheres (smooth normals)
#   sliver_*  curled metal slivers (jacket / sheet-metal spall)
# usage: python3 gen_meshes.py  -> meshes/*.obj (+ meshes/index.json: per mesh "flat axis" for settling)
import json
import math
import os
import random

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "meshes")
os.makedirs(OUT, exist_ok=True)


def sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def add(a, b): return (a[0] + b[0], a[1] + b[1], a[2] + b[2])
def mul(a, s): return (a[0] * s, a[1] * s, a[2] * s)
def dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def norm(a):
    l = math.sqrt(dot(a, a))
    return (a[0] / l, a[1] / l, a[2] / l) if l > 1e-12 else (0.0, 0.0, 1.0)


def rand_dir(rng):
    while True:
        v = (rng.uniform(-1, 1), rng.uniform(-1, 1), rng.uniform(-1, 1))
        if 0.05 < dot(v, v) <= 1.0:
            return norm(v)


# ---------------------------------------------------------------- convex polytope by plane clipping
def box_faces(sx, sy, sz):
    x, y, z = sx / 2, sy / 2, sz / 2
    P = [(-x, -y, -z), (x, -y, -z), (x, y, -z), (-x, y, -z), (-x, -y, z), (x, -y, z), (x, y, z), (-x, y, z)]
    idx = [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (2, 3, 7, 6), (1, 2, 6, 5), (0, 4, 7, 3)]
    return [[P[i] for i in f] for f in idx]


def clip(faces, n, d):
    """keep n.p <= d"""
    out, cut = [], []
    for f in faces:
        res = []
        for i in range(len(f)):
            a, b = f[i], f[(i + 1) % len(f)]
            da, db = dot(n, a) - d, dot(n, b) - d
            if da <= 0:
                res.append(a)
            if (da < 0 < db) or (db < 0 < da):
                t = da / (da - db)
                p = add(a, mul(sub(b, a), t))
                res.append(p)
                cut.append(p)
            elif da == 0:
                cut.append(a)
        if len(res) >= 3:
            out.append(res)
    # cap polygon
    uniq = []
    for p in cut:
        if all(dot(sub(p, q), sub(p, q)) > 1e-10 for q in uniq):
            uniq.append(p)
    if len(uniq) >= 3:
        c = mul(uniq[0], 0.0)
        for p in uniq:
            c = add(c, p)
        c = mul(c, 1.0 / len(uniq))
        u = norm(sub(uniq[0], c))
        v = cross(n, u)
        uniq.sort(key=lambda p: math.atan2(dot(sub(p, c), v), dot(sub(p, c), u)))
        out.append(uniq)   # CCW about +n (outward)
    return out


def tris_of(faces):
    T = []
    for f in faces:
        for i in range(1, len(f) - 1):
            T.append((f[0], f[i], f[i + 1]))
    return T


# ---------------------------------------------------------------- generators (return list of triangles, outward CCW)
def chip(rng):
    faces = box_faces(1.0, rng.uniform(0.6, 0.9), rng.uniform(0.28, 0.55))
    for _ in range(rng.randint(6, 10)):
        n = rand_dir(rng)
        # support of the current shape along n
        sup = max(dot(n, p) for f in faces for p in f)
        faces = clip(faces, n, sup * rng.uniform(0.45, 0.85))
    return tris_of(faces), False


def shard(rng):
    k = rng.choice([3, 3, 4, 4, 5])
    pts = []
    base = rng.uniform(0, 2 * math.pi)
    for i in range(k):
        a = base + 2 * math.pi * i / k + rng.uniform(-0.5, 0.5) * (2 * math.pi / k) * 0.6
        r = rng.uniform(0.35, 1.0) * (1.6 if i == 0 else 1.0)    # one long sharp point
        pts.append((math.cos(a) * r, math.sin(a) * r))
    th = rng.uniform(0.07, 0.14)
    top = [(x, y, th / 2) for x, y in pts]
    bot = [(x, y, -th / 2) for x, y in reversed(pts)]
    faces = [top, bot]
    for i in range(k):
        a, b = pts[i], pts[(i + 1) % k]
        faces.append([(a[0], a[1], -th / 2), (b[0], b[1], -th / 2), (b[0], b[1], th / 2), (a[0], a[1], th / 2)])
    return tris_of(faces), False


def plate(rng, k, th, curl, irregular=0.35, strips=4):
    """thin curled plate: an irregular convex outline, bent about Y (z += curl * x^2), split into strips along X"""
    pts = []
    base = rng.uniform(0, 2 * math.pi)
    for i in range(k):
        a = base + 2 * math.pi * i / k + rng.uniform(-irregular, irregular)
        r = rng.uniform(0.6, 1.0)
        pts.append((math.cos(a) * r, math.sin(a) * r * rng.uniform(0.55, 0.9)))
    xs = [p[0] for p in pts]
    x0, x1 = min(xs), max(xs)
    cuts = [x0 + (x1 - x0) * i / strips for i in range(1, strips)]
    # slice the outline polygon into strips (convex: clip by x-planes)
    def clip2(poly, nx, d):
        res = []
        for i in range(len(poly)):
            a, b = poly[i], poly[(i + 1) % len(poly)]
            da, db = nx * a[0] - d, nx * b[0] - d
            if da <= 0:
                res.append(a)
            if (da < 0 < db) or (db < 0 < da):
                t = da / (da - db)
                res.append((a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t))
        return res
    bounds = [x0 - 1] + cuts + [x1 + 1]
    T = []
    def z(x): return curl * x * x
    for i in range(len(bounds) - 1):
        poly = clip2(clip2(pts, 1.0, bounds[i + 1]), -1.0, -bounds[i])
        if len(poly) < 3:
            continue
        top = [(x, y, z(x) + th / 2) for x, y in poly]
        bot = [(x, y, z(x) - th / 2) for x, y in reversed(poly)]
        T += tris_of([top, bot])
    # rim (outline edges) as quads following the curl
    for i in range(k):
        a, b = pts[i], pts[(i + 1) % k]
        steps = 3
        for s in range(steps):
            p = (a[0] + (b[0] - a[0]) * s / steps, a[1] + (b[1] - a[1]) * s / steps)
            q = (a[0] + (b[0] - a[0]) * (s + 1) / steps, a[1] + (b[1] - a[1]) * (s + 1) / steps)
            T += tris_of([[(p[0], p[1], z(p[0]) - th / 2), (q[0], q[1], z(q[0]) - th / 2), (q[0], q[1], z(q[0]) + th / 2), (p[0], p[1], z(p[0]) + th / 2)]])
    return T, True


def flake(rng):
    return plate(rng, rng.randint(5, 7), rng.uniform(0.03, 0.05), rng.uniform(0.15, 0.45))[0], True


def splinter(rng):
    """tapered twisted prism along X: rectangular rings, jagged pointed ends"""
    n = 7
    L = 1.0
    w0, t0 = rng.uniform(0.07, 0.13), rng.uniform(0.035, 0.07)
    bend = rng.uniform(-0.08, 0.08)
    twist = rng.uniform(-0.8, 0.8)
    rings = []
    for i in range(n + 1):
        u = i / n
        x = (u - 0.5) * L
        # taper to points at both ends (jagged: random end widths), fibre thickness wobble
        taper = math.sin(math.pi * min(max(u, 0.0), 1.0)) ** 0.6
        if i in (0, n):
            taper = rng.uniform(0.0, 0.25)
        w = w0 * taper * rng.uniform(0.8, 1.2)
        t = t0 * taper * rng.uniform(0.8, 1.2)
        a = twist * u
        ca, sa = math.cos(a), math.sin(a)
        zc = bend * math.sin(math.pi * u)
        yc = rng.uniform(-0.01, 0.01)
        ring = []
        for (yy, zz) in ((-w / 2, -t / 2), (w / 2, -t / 2), (w / 2, t / 2), (-w / 2, t / 2)):
            ring.append((x + rng.uniform(-0.02, 0.02) * (1 if i in (0, n) else 0.2), yc + yy * ca - zz * sa, zc + yy * sa + zz * ca))
        rings.append(ring)
    T = []
    for i in range(n):
        A, B = rings[i], rings[i + 1]
        for j in range(4):
            a0, a1, b0, b1 = A[j], A[(j + 1) % 4], B[j], B[(j + 1) % 4]
            T.append((a0, b1, b0)); T.append((a0, a1, b1))
    # end caps
    T += tris_of([rings[0][::-1]])
    T += tris_of([rings[n]])
    return T, False


def sliver(rng):
    """curled metal strip: a narrow plate bent strongly"""
    T, _ = plate(rng, 6, rng.uniform(0.025, 0.04), rng.uniform(0.6, 1.1), irregular=0.2, strips=6)
    # squash in Y to a strip
    T = [tuple((p[0], p[1] * 0.35, p[2]) for p in t) for t in T]
    return T, True


def clod(rng):
    # icosphere level 1 with radial noise, slightly flattened
    t = (1 + 5 ** 0.5) / 2
    V = [norm(v) for v in [(-1, t, 0), (1, t, 0), (-1, -t, 0), (1, -t, 0), (0, -1, t), (0, 1, t), (0, -1, -t), (0, 1, -t),
                           (t, 0, -1), (t, 0, 1), (-t, 0, -1), (-t, 0, 1)]]
    F = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2), (10, 7, 6), (7, 1, 8),
         (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10), (8, 6, 7), (9, 8, 1)]
    for _ in range(1):
        mid = {}
        def m(a, b):
            k = (min(a, b), max(a, b))
            if k not in mid:
                V.append(norm(mul(add(V[a], V[b]), 0.5)))
                mid[k] = len(V) - 1
            return mid[k]
        F2 = []
        for a, b, c in F:
            ab, bc, ca = m(a, b), m(b, c), m(c, a)
            F2 += [(a, ab, ca), (b, bc, ab), (c, ca, bc), (ab, bc, ca)]
        F = F2
    sq = (1.0, rng.uniform(0.7, 0.9), rng.uniform(0.5, 0.75))
    lumps = [(rand_dir(rng), rng.uniform(0.1, 0.25)) for _ in range(5)]
    P = []
    for v in V:
        r = 1.0 + rng.uniform(-0.08, 0.08) + sum(a * max(0.0, dot(v, d)) ** 3 for d, a in lumps)
        P.append((v[0] * r * sq[0], v[1] * r * sq[1], v[2] * r * sq[2]))
    return [(P[a], P[b], P[c]) for a, b, c in F], True   # smooth


# ---------------------------------------------------------------- normalise + write
def write_obj(path, T, smooth):
    pts = [p for t in T for p in t]
    lo = [min(p[i] for p in pts) for i in range(3)]
    hi = [max(p[i] for p in pts) for i in range(3)]
    c = [(lo[i] + hi[i]) / 2 for i in range(3)]
    ext = max(hi[i] - lo[i] for i in range(3))
    s = 10.0 / ext   # max extent 10 cm (instance scale = size_cm / 10)
    T = [tuple(tuple((p[i] - c[i]) * s for i in range(3)) for p in t) for t in T]
    # drop degenerate triangles
    T = [t for t in T if math.sqrt(dot(cross(sub(t[1], t[0]), sub(t[2], t[0])), cross(sub(t[1], t[0]), sub(t[2], t[0])))) > 1e-4]
    lines = ["# W2 VFX debris mesh"]
    vid = {}
    verts, normals, faces = [], [], []
    vn_smooth = {}
    if smooth:
        for t in T:
            n = cross(sub(t[1], t[0]), sub(t[2], t[0]))
            for p in t:
                k = tuple(round(x, 5) for x in p)
                o = vn_smooth.get(k, (0.0, 0.0, 0.0))
                vn_smooth[k] = add(o, n)
    for t in T:
        fn = norm(cross(sub(t[1], t[0]), sub(t[2], t[0])))
        idx = []
        for p in t:
            k = tuple(round(x, 5) for x in p)
            if k not in vid:
                vid[k] = len(verts) + 1
                verts.append(p)
            n = norm(vn_smooth[k]) if smooth else fn
            normals.append(n)
            idx.append((vid[k], len(normals)))
        faces.append(idx)
    # UVs: box projection from the dominant face normal (1 UV = 10 cm)
    uvs = []
    for f, t in zip(faces, T):
        fn = norm(cross(sub(t[1], t[0]), sub(t[2], t[0])))
        ax = max(range(3), key=lambda i: abs(fn[i]))
        a, b = [(1, 2), (0, 2), (0, 1)][ax]
        for p in t:
            uvs.append((p[a] / 10.0 + 0.5, p[b] / 10.0 + 0.5))
    for v in verts:
        lines.append("v %.5f %.5f %.5f" % v)
    for uv in uvs:
        lines.append("vt %.5f %.5f" % uv)
    for n in normals:
        lines.append("vn %.5f %.5f %.5f" % n)
    k = 0
    for f in faces:
        parts = []
        for (vi, ni) in f:
            k += 1
            parts.append("%d/%d/%d" % (vi, k, ni))
        lines.append("f " + " ".join(parts))
    with open(path, "w") as fh:
        fh.write("\n".join(lines) + "\n")
    return len(T), [hi[i] - lo[i] for i in range(3)]


def main():
    rng = random.Random(20261126)
    specs = [("chip", chip, 8), ("splinter", splinter, 6), ("shard", shard, 6), ("flake", flake, 5), ("clod", clod, 4), ("sliver", sliver, 3)]
    index = {}
    for name, fn, count in specs:
        for i in range(count):
            T, smooth = fn(rng)
            tag = "%s_%d" % (name, i)
            ntri, ext = write_obj(os.path.join(OUT, "SM_BRV_%s.obj" % tag), T, smooth)
            # thinnest axis = the one that ends up vertical when the piece lies at rest
            s = 10.0 / max(ext)
            ext = [e * s for e in ext]
            flat = min(range(3), key=lambda a: ext[a])
            index["SM_BRV_" + tag] = {"family": name, "tris": ntri, "extent": [round(e, 3) for e in ext], "flatAxis": flat}
            print(tag, ntri, "tris", [round(e, 2) for e in ext])
    with open(os.path.join(OUT, "index.json"), "w") as fh:
        json.dump(index, fh, indent=1)


main()
