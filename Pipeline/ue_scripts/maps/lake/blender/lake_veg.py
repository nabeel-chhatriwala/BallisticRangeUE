# W14 LAKE props: reed clumps (opaque ribbon geometry, vertex colour R = wind weight, G = per-blade random) and
# the round hay bale (spiral-rolled end faces). Used by gen_props.py.
import bpy, bmesh, math, random
from mathutils import Vector, Quaternion, Matrix
import lake_props_lib as L

TAU = L.TAU
DOWN = Vector((0, 0, -1))
LEAF, HEAD = 0, 1


class VegBM:
    """one bmesh with UV0 + a POINT float colour attribute 'Col' (R wind weight, G blade random)"""

    def __init__(self):
        self.bm = bmesh.new()
        self.uv = self.bm.loops.layers.uv.new("UVMap")
        self.col = self.bm.verts.layers.float_color.new("Col")

    def vert(self, p, R, G):
        v = self.bm.verts.new(p)
        v[self.col] = (max(0.0, min(1.0, R)), G, 0.0, 1.0)
        return v

    def ribbon(self, spine, sides, widths, R, G, mi):
        """flat tapered ribbon: rows across the spine; u across 0..1, v along 0..1"""
        n = len(spine) - 1
        rows = []
        for k, p in enumerate(spine):
            h = sides[k] * (widths[k] * 0.5)
            rows.append((self.vert(p - h, R[k], G), self.vert(p + h, R[k], G)))
        for k in range(n):
            f = self.bm.faces.new((rows[k][0], rows[k][1], rows[k + 1][1], rows[k + 1][0]))
            f.material_index = mi
            f.smooth = True
            t0, t1 = k / n, (k + 1) / n
            for l, uv in zip(f.loops, ((0, t0), (1, t0), (1, t1), (0, t1))):
                l[self.uv].uv = uv
        return 2 * n

    def tube(self, spine, sides, radii, R, G, mis, nsides=3, tip=True):
        """thin tube (stem) around a spine; the top closes to a point when tip; u around 0..1, v along 0..1.
        mis: material index per segment"""
        n = len(spine) - 1
        rings = []
        for k, p in enumerate(spine):
            if k == n and tip:
                rings.append([self.vert(p, R[k], G)])
                continue
            d = (spine[min(k + 1, n)] - spine[max(k - 1, 0)]).normalized()
            s = sides[k] - d * sides[k].dot(d)
            s.normalize()
            b = d.cross(s)
            rings.append([self.vert(p + (s * math.cos(TAU * j / nsides) + b * math.sin(TAU * j / nsides)) * radii[k],
                                    R[k], G) for j in range(nsides)])
        tris = 0
        for k in range(n):
            ra, rb = rings[k], rings[k + 1]
            t0, t1 = k / n, (k + 1) / n
            for j in range(nsides):
                j2 = (j + 1) % nsides
                if len(rb) == 1:
                    f = self.bm.faces.new((ra[j], ra[j2], rb[0]))
                    uvs = ((j / nsides, t0), ((j + 1) / nsides, t0), ((j + 0.5) / nsides, t1))
                    tris += 1
                else:
                    f = self.bm.faces.new((ra[j], ra[j2], rb[j2], rb[j]))
                    uvs = ((j / nsides, t0), ((j + 1) / nsides, t0), ((j + 1) / nsides, t1), (j / nsides, t1))
                    tris += 2
                f.material_index = mis[k]
                f.smooth = True
                for l, uv in zip(f.loops, uvs):
                    l[self.uv].uv = uv
        return tris


def grow(base, d0, side0, length, nseg, bend, bend_pow=2.0, twist=0.0):
    """spine of a blade: starts along d0, droops toward -Z by `bend` radians in total (curvature growing with
    bend_pow), twists by `twist` radians around itself. Returns (points, side vectors)"""
    d = Vector(d0).normalized()
    s = Vector(side0) - d * Vector(side0).dot(d)
    if s.length < 1e-6:
        s = d.orthogonal()
    s.normalize()
    w = [((k + 0.5) / nseg) ** bend_pow for k in range(nseg)]
    sw = sum(w)
    pts, sides = [Vector(base)], [s.copy()]
    p = Vector(base)
    seg = length / nseg
    for k in range(nseg):
        dth = bend * w[k] / sw
        ax = d.cross(DOWN)
        if ax.length > 1e-5:
            # never droop past straight down
            dth = min(dth, max(0.0, d.angle(DOWN) - 0.15))
            q = Quaternion(ax.normalized(), dth)
            d = q @ d
            s = q @ s
        s = Quaternion(d, twist / nseg) @ s
        s = (s - d * s.dot(d)).normalized()
        p = p + d * seg
        pts.append(p.copy())
        sides.append(s.copy())
    return pts, sides


def taper(w0, tip, n, p=1.2, t0=0.0):
    return [tip + (w0 - tip) * (1.0 - (t0 + (1 - t0) * k / n) ** p) for k in range(n + 1)]


def sample(pts, t):
    """point on a polyline at parameter t (0..1 by index)"""
    n = len(pts) - 1
    f = max(0.0, min(1.0, t)) * n
    i = min(int(f), n - 1)
    return pts[i].lerp(pts[i + 1], f - i), i


def lean_dir(az, ang):
    return Vector((math.sin(ang) * math.cos(az), math.sin(ang) * math.sin(az), math.cos(ang)))


def hside(az):
    return Vector((-math.sin(az), math.cos(az), 0.0))


def leaf(V, rng, base, az, ang, length, w0, nseg, bend, twist, R0, p=1.2, bend_pow=1.6, rmax=None):
    """one strap leaf; rmax limits the horizontal reach from the clump axis (lean + droop relaxed until it fits)"""
    for _ in range(14):
        pts, sides = grow(base, lean_dir(az, ang), hside(az), length, nseg, bend, bend_pow, twist)
        if rmax is None or max(math.hypot(q.x, q.y) for q in pts) <= rmax:
            break
        bend *= 0.82
        ang *= 0.85
    R = [R0 + (1 - R0) * k / nseg for k in range(nseg + 1)]
    return V.ribbon(pts, sides, taper(w0, 0.001, nseg, p), R, rng.random(), LEAF)


def finish_veg(V, name, notes, budget=2500):
    ob = L.obj_from_bm("SM_Lake_" + name, V.bm, ["Lake_Reed_Leaf", "Lake_Reed_Leaf_Head"], smooth=None,
                       recalc=False)
    for p in ob.data.polygons:
        p.use_smooth = True
    return L.finish(name, [ob], "base centre of the clump at the origin (ground level); blades start 5 cm below z 0",
                    notes=notes, vcol=True, tri_budget=budget, closed_expect=False)


VEG_NOTE = ("Opaque single-sided ribbons (use a two-sided material, no alpha). COLOR_0 is DATA, not a tint (do not "
            "multiply it into base colour; linear floats): R = wind weight "
            "0 at the blade base -> 1 at the tip (leaves on stems start at the stem's value at the attachment point); "
            "G = random 0..1 per blade (stem and its head share one value); B = 0. UV0: u across the blade 0..1, "
            "v along it 0 (base) .. 1 (tip); stems: u around 0..1. Symmetric enough to rotate freely about Z.")


# ------------------------------------------------------------------------------------------------ reeds
def reed_a():
    """common reed (Phragmites): culms with alternate strap leaves, a few drooping plumes"""
    L.reset()
    rng = random.Random(1401)
    V = VegBM()
    nst = 11
    hs = sorted([rng.uniform(1.6, 2.4) for _ in range(nst)])
    plume_idx = set(range(nst - 4, nst))          # the 4 tallest culms carry plumes
    order = list(range(nst)); rng.shuffle(order)
    tris = 0
    for i, hi in enumerate(order):
        H = hs[hi]
        a = TAU * i / nst + rng.uniform(-0.25, 0.25)
        rad = 0.10 * math.sqrt(rng.uniform(0.05, 1.0))
        base = Vector((rad * math.cos(a), rad * math.sin(a), -0.05))
        az = a + rng.uniform(-0.6, 0.6)
        plume = hi in plume_idx
        nseg = 8
        pts, sides = grow(base, lean_dir(az, rng.uniform(0.01, 0.06)), hside(az), H + 0.05, nseg,
                          rng.uniform(0.25, 0.45) if plume else rng.uniform(0.04, 0.15), 3.0)
        R = [k / nseg for k in range(nseg + 1)]
        G = rng.random()
        radii = [0.0045 - 0.0022 * k / nseg for k in range(nseg + 1)]
        tris += V.tube(pts, sides, radii, R, G, [LEAF] * nseg, nsides=3, tip=True)
        # alternate leaves along the culm
        nl = 5 if H < 2.0 else 6
        az_l = rng.uniform(0, TAU)
        for k in range(nl):
            ta = 0.10 + 0.66 * k / (nl - 1) + rng.uniform(-0.03, 0.03)
            p, _ = sample(pts, ta)
            az_l += math.pi + rng.uniform(-0.7, 0.7)
            ln = rng.uniform(0.28, 0.44) * (1.0 - 0.25 * ta)
            tris += leaf(V, rng, p, az_l, rng.uniform(0.35, 0.65), ln, rng.uniform(0.012, 0.015), 6,
                         rng.uniform(0.5, 1.1), rng.uniform(-0.9, 0.9), ta, p=1.1, rmax=0.43)
        if plume:
            # panicle: branches along the top 0.32 m, all swept to the culm's droop side
            top_len = 0.32 / (H + 0.05)
            pd = (pts[-1] - pts[-2]).normalized()
            paz = math.atan2(pd.y, pd.x) if abs(pd.z) < 0.999 else az
            for b in range(11):
                tb = 1.0 - top_len * (b + 0.5) / 11
                p, _ = sample(pts, tb)
                baz = paz + rng.uniform(-0.9, 0.9)
                ln = rng.uniform(0.10, 0.22) * (0.6 + 0.4 * b / 10)
                bp, bs = grow(p, lean_dir(baz, rng.uniform(0.5, 1.0)), hside(baz), ln, 3, rng.uniform(0.6, 1.2), 1.0,
                              rng.uniform(-0.6, 0.6))
                w = [0.006, 0.016, 0.014, 0.002]
                Rb = [tb + (1 - tb) * k / 3 for k in range(4)]
                tris += V.ribbon(bp, bs, w, Rb, G, HEAD)
    return finish_veg(V, "Reed_A", "Common reed (Phragmites), 11 culms 1.6-2.4 m, ~60 alternate strap leaves, 4 "
                      "drooping plumes (Lake_Reed_Leaf_Head). " + VEG_NOTE)


def reed_b():
    """sedge / rush clump: dense arching blades + a few upright culms with brown flower clusters"""
    L.reset()
    rng = random.Random(1402)
    V = VegBM()
    nb = 92
    for i in range(nb):
        u = rng.random()
        rad = 0.075 * math.sqrt(u)
        a = rng.uniform(0, TAU)
        base = Vector((rad * math.cos(a), rad * math.sin(a), -0.05))
        az = a + rng.uniform(-0.5, 0.5)
        outer = math.sqrt(u)
        ang = 0.04 + 0.32 * outer + rng.uniform(0, 0.12)
        ln = rng.uniform(0.95, 1.5) * (1.0 - 0.15 * outer)
        bend = 0.15 + 1.1 * outer * rng.uniform(0.5, 1.0)
        leaf(V, rng, base, az, ang, ln, rng.uniform(0.008, 0.011), 6, bend, rng.uniform(-0.7, 0.7), 0.0, p=1.3,
             bend_pow=2.2, rmax=rng.uniform(0.36, 0.44))
    for i in range(8):
        a = rng.uniform(0, TAU)
        rad = 0.05 * math.sqrt(rng.random())
        base = Vector((rad * math.cos(a), rad * math.sin(a), -0.05))
        H = rng.uniform(1.0, 1.4)
        nseg = 6
        pts, sides = grow(base, lean_dir(a, rng.uniform(0.02, 0.12)), hside(a), H, nseg, rng.uniform(0.05, 0.2), 2.0)
        R = [k / nseg for k in range(nseg + 1)]
        G = rng.random()
        V.tube(pts, sides, [0.0028 - 0.0012 * k / nseg for k in range(nseg + 1)], R, G, [LEAF] * nseg, nsides=3)
        # lateral flower cluster at 80-88 % height
        tc = rng.uniform(0.8, 0.88)
        p, _ = sample(pts, tc)
        caz = rng.uniform(0, TAU)
        cp, cs = grow(p, lean_dir(caz, rng.uniform(0.5, 0.9)), hside(caz), 0.06, 3, 0.4, 1.0)
        V.tube(cp, cs, [0.004, 0.009, 0.008, 0.0], [tc] * 4, G, [HEAD] * 3, nsides=5, tip=True)
    return finish_veg(V, "Reed_B", "Sedge / rush clump 0.9-1.4 m: 92 arching blades + 8 upright culms with small "
                      "brown flower clusters (Lake_Reed_Leaf_Head). " + VEG_NOTE)


def reed_c():
    """cattail (Typha): fans of long strap leaves + stems with brown sausage heads and thin spikes"""
    L.reset()
    rng = random.Random(1403)
    V = VegBM()
    shoots = []
    for i in range(7):
        a = TAU * i / 7 + rng.uniform(-0.3, 0.3)
        rad = 0.12 * math.sqrt(rng.uniform(0.1, 1.0))
        shoots.append((Vector((rad * math.cos(a), rad * math.sin(a), -0.05)), rng.uniform(0, math.pi), a))
    nl = 0
    for (sb, fan, a) in shoots:
        n = rng.choice((4, 5, 5, 6))
        for k in range(n):
            if nl >= 36:
                break
            nl += 1
            side = 1 if k % 2 else -1
            az = fan + (0 if side > 0 else math.pi) + rng.uniform(-0.35, 0.35)
            inner = k < 2
            ang = rng.uniform(0.03, 0.12) if inner else rng.uniform(0.10, 0.28)
            ln = rng.uniform(1.6, 2.0) if inner else rng.uniform(1.4, 1.85)
            bend = rng.uniform(0.15, 0.45) if inner else rng.uniform(0.5, 1.15)
            base = sb + Vector((rng.uniform(-0.015, 0.015), rng.uniform(-0.015, 0.015), 0))
            leaf(V, rng, base, az, ang, ln, rng.uniform(0.012, 0.015), 8, bend, rng.uniform(-1.4, 1.4), 0.0, p=4.0,
                 bend_pow=2.4, rmax=rng.uniform(0.36, 0.44))
    heads = 5
    for i in range(heads):
        sb, fan, a = shoots[(i * 3) % len(shoots)]
        base = sb + Vector((rng.uniform(-0.02, 0.02), rng.uniform(-0.02, 0.02), 0))
        Htot = rng.uniform(1.78, 1.98)
        az = a + rng.uniform(-0.8, 0.8)
        nseg = 10
        pts, sides = grow(base, lean_dir(az, rng.uniform(0.02, 0.07)), hside(az), Htot + 0.05, nseg,
                          rng.uniform(0.04, 0.12), 2.0)
        # head occupies [h0, h1] of the stem length; spike above it
        spike = rng.uniform(0.10, 0.15)
        h1 = 1.0 - spike / (Htot + 0.05)
        h0 = h1 - 0.20 / (Htot + 0.05)
        # resample: stem rows up to h0, head rows, spike rows (shared spine)
        ts = [h0 * k / 6 for k in range(6)] + [h0 + (h1 - h0) * k / 5 for k in range(6)] + \
             [h1 + (1 - h1) * k / 2 for k in range(1, 3)]
        sp = [sample(pts, t)[0] for t in ts]
        ss = [sides[min(int(t * nseg), nseg)] for t in ts]
        radii = []
        for t in ts:
            if t < h0 - 1e-6:
                radii.append(0.0042 - 0.001 * t / h0)
            elif t <= h1 + 1e-6:
                x = (t - h0) / (h1 - h0)
                radii.append(0.0035 + (0.0125 - 0.0035) * min(1.0, math.sin(math.pi * x) * 2.2) ** 0.6)
            else:
                radii.append(0.0022)
        mis = [HEAD if ts[k] >= h0 - 1e-6 else LEAF for k in range(len(ts) - 1)]
        G = rng.random()
        V.tube(sp, ss, radii, [t for t in ts], G, mis, nsides=8, tip=True)
    return finish_veg(V, "Reed_C", "Cattail (Typha): 36 long strap leaves 1.4-2.0 m in 7 fan shoots, 5 stems "
                      "~1.8-2.0 m with brown sausage heads 2.5 x 20 cm + thin spikes (Lake_Reed_Leaf_Head). " + VEG_NOTE)


# ------------------------------------------------------------------------------------------------ hay bale
def hay_bale():
    """round bale 1.5 dia x 1.2 wide, axis along X, lying on its round side; spiral-rolled end faces"""
    L.reset()
    n, T = 32, 9
    Re, Rmax, Rside, W, rc = 0.63, 0.75, 0.72, 0.6, 0.09
    p = Re / T
    depth = 0.014
    bm, uvl = L.bm_new()
    zc = Rmax

    def P(x, r, th):
        return Vector((x, r * math.cos(th), zc + r * math.sin(th)))

    th = [TAU * i / n - math.pi / 2 for i in range(n)]     # i = 0 at the bottom (contact line)
    # side rings: corner arc (-x), barrel, corner arc (+x)
    prof = []
    for k in (3, 2, 1):
        ph = math.pi / 2 * k / 3
        prof.append((-(W - rc) - rc * math.sin(ph), Re + rc * math.cos(ph)))
    xs = (-0.51, -0.34, -0.17, 0.0, 0.17, 0.34, 0.51)
    for x in xs:
        prof.append((x, Rside + (Rmax - Rside) * (1 - (x / 0.51) ** 2)))
    for k in (1, 2, 3):
        ph = math.pi / 2 * k / 3
        prof.append(((W - rc) + rc * math.sin(ph), Re + rc * math.cos(ph)))
    rings = [[bm.verts.new(P(x, r, th[i])) for i in range(n)] for (x, r) in prof]
    vacc = [0.0]
    for k in range(1, len(prof)):
        vacc.append(vacc[-1] + math.hypot(prof[k][0] - prof[k - 1][0], prof[k][1] - prof[k - 1][1]))
    for k in range(len(rings) - 1):
        for i in range(n):
            j = (i + 1) % n
            f = bm.faces.new((rings[k][i], rings[k][j], rings[k + 1][j], rings[k + 1][i]))
            for l, (ci, kk) in zip(f.loops, ((i, k), (i + 1, k), (i + 1, k + 1), (i, k + 1))):
                l[uvl].uv = (TAU * ci / n * Rside, prof[kk][0])

    def end_face(sgn, C):
        """spiral roll: ridge spiral A (r = p*s) and groove spiral B (r = p*(s+0.5)) between turns"""
        def X(r, groove):
            return sgn * (W + 0.02 * (1 - (r / Re) ** 2) - (depth if groove else 0.0))
        A = {}
        for q in range(T * n):
            r = p * q / n
            A[q] = bm.verts.new(P(X(r, False), r, th[q % n])) if q else bm.verts.new(P(X(0, False), 0, 0))
        A[T * n] = C[0]
        B = {q: bm.verts.new(P(X(p * (q / n + 0.5), True), p * (q / n + 0.5), th[q % n]))
             for q in range((T - 1) * n + 1)}
        faces = []
        # inner fan (the last fan triangle is split at B[0], which lies on the radial edge A0-A[n])
        for q in range(1, n - 1):
            faces.append((A[0], A[q], A[q + 1]))
        faces.append((A[0], A[n - 1], B[0]))
        faces.append((B[0], A[n - 1], A[n]))
        # spiral strip
        for q in range((T - 1) * n):
            faces.append((A[q], A[q + 1], B[q + 1], B[q]))
            faces.append((B[q], B[q + 1], A[q + n + 1], A[q + n]))
        # outer crescent between the last turn and the rim circle (first cell split at the last B)
        q0 = (T - 1) * n
        Bl = B[q0]
        faces.append((Bl, A[q0], A[q0 + 1]))
        faces.append((Bl, A[q0 + 1], C[1]))
        faces.append((Bl, C[1], C[0]))
        for i in range(1, n - 1):
            faces.append((A[q0 + i], A[q0 + i + 1], C[i + 1], C[i]))
        faces.append((A[q0 + n - 1], C[0], C[n - 1]))
        for vs in faces:
            f = bm.faces.new(vs)
            for l in f.loops:
                l[uvl].uv = (l.vert.co.y, l.vert.co.z)

    end_face(1, rings[-1])
    end_face(-1, rings[0])
    ob = L.obj_from_bm("SM_Lake_HayBale", bm, "Lake_HayBale_Sack", smooth=50)
    return L.finish("HayBale", [ob], "bottom centre (contact line at the middle of the barrel) at the origin",
                    notes="Round bale lying on its round side, axis along X. Barrel bulge 1.44 -> 1.50 m, rounded "
                          "edges (r 9 cm), end faces carry a 9-turn spiral groove (geometry). UV0 world scale: barrel "
                          "u = circumference (metres), v = x; end faces planar (y, z). Closed solid.",
                    tri_budget=4000)
