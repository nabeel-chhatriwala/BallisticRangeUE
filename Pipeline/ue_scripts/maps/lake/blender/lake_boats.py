# W14 LAKE props: boats (rowing boat, GRP sailing dinghy, patrol launch) + mooring buoy helpers.
# Hulls are lofted from a station function sec(x) -> starboard half-section [(y, z)] keel..sheer. The shell is a
# closed solid: outer skin + inner skin offset by the true wall thickness t (normal offset, kept on the station
# planes) + rim; the bow is a separate closed solid (foredeck), the transom a closed slab. Bow toward +X, waterline
# at z = 0, mid-length at x = 0, symmetric about the XZ plane.
import bpy, bmesh, math
from mathutils import Vector, Matrix, Euler
import lake_props_lib as L

TAU = L.TAU


def lin(a, b, n):
    return [a + (b - a) * i / (n - 1) for i in range(n)]


class Hull:
    def __init__(self, sec, t):
        self.sec, self.t = sec, t

    def full(self, x):
        s = self.sec(x)
        return [Vector((x, -y, z)) for (y, z) in reversed(s[1:])] + [Vector((x, y, z)) for (y, z) in s]

    def inner(self, x):
        O = self.full(x)
        h = 1e-3
        Op, Om = self.full(x + h), self.full(x - h)
        M = len(O)
        res = []
        for j in range(M):
            Tx = (Op[j] - Om[j]) / (2 * h)
            Tj = O[min(j + 1, M - 1)] - O[max(j - 1, 0)]
            n = Tj.cross(Tx)
            n.normalize()
            q = max(n.y * n.y + n.z * n.z, 0.35)
            res.append(O[j] - Vector((0, n.y, n.z)) * (self.t / q))
        return res

    @staticmethod
    def _y_at(pts, z):
        K = (len(pts) + 1) // 2
        st = pts[K - 1:]
        for a, b in zip(st, st[1:]):
            if (a.z - z) * (b.z - z) <= 0 and abs(b.z - a.z) > 1e-9:
                f = (z - a.z) / (b.z - a.z)
                return a.y + (b.y - a.y) * f
        return None

    def y_in(self, x, z):
        return self._y_at(self.inner(x), z)

    def y_out(self, x, z):
        return self._y_at(self.full(x), z)

    def sheer(self, x):
        return self.sec(x)[-1]

    def keel_in(self, x):
        I = self.inner(x)
        return I[(len(I) - 1) // 2].z


OUTB, INB, RIM, CAP0, CAP1, DECK = 100, 101, 102, 103, 104, 105    # symbolic face kinds -> mapped per boat


def build_shell(bm, H, xs):
    loops = []
    for x in xs:
        O, I = H.full(x), H.inner(x)
        loops.append([bm.verts.new(p) for p in O + list(reversed(I))])
    M = len(H.full(xs[0]))
    N = 2 * M

    def kind(e):
        if e < M - 1:
            return OUTB
        if e == M - 1 or e == N - 1:
            return RIM
        return INB
    for i in range(len(xs) - 1):
        A, B = loops[i], loops[i + 1]
        for e in range(N):
            e2 = (e + 1) % N
            f = bm.faces.new((A[e], A[e2], B[e2], B[e]))
            f.material_index = kind(e)
    for lp, k in ((loops[0], CAP0), (loops[-1], CAP1)):
        for j in range(M - 1):
            f = bm.faces.new((lp[j], lp[j + 1], lp[N - 2 - j], lp[N - 1 - j]))
            f.material_index = k


def build_bow(bm, H, xs, crown):
    """solid bow block from xs[0] to the stem xs[-1] with a crowned deck"""
    loops = []
    for x in xs:
        O = H.full(x)
        ys, zs = H.sheer(x)
        loops.append([bm.verts.new(p) for p in O + [Vector((x, 0, zs + crown))]])
    M = len(loops[0]) - 1
    N = M + 1
    K = (M + 1) // 2
    for i in range(len(xs) - 1):
        A, B = loops[i], loops[i + 1]
        for e in range(N):
            e2 = (e + 1) % N
            f = bm.faces.new((A[e], A[e2], B[e2], B[e]))
            f.material_index = OUTB if e < M - 1 else DECK
    for lp, k in ((loops[0], CAP0), (loops[-1], CAP1)):
        f = bm.faces.new((lp[K - 1], lp[K - 2], lp[K]))
        f.material_index = k
        for j in range(1, K - 1):
            f = bm.faces.new((lp[K - 1 - j], lp[K - 2 - j], lp[K + j], lp[K - 1 + j]))
            f.material_index = k
        f = bm.faces.new((lp[0], lp[M - 1], lp[M]))
        f.material_index = k


def build_transom(bm, H, x0, x1):
    O = H.full(x1)
    A = [bm.verts.new((x0, p.y, p.z)) for p in O]
    B = [bm.verts.new((x1, p.y, p.z)) for p in O]
    f = bm.faces.new(A); f.material_index = OUTB
    f = bm.faces.new(list(reversed(B))); f.material_index = INB
    n = len(O)
    for i in range(n):
        j = (i + 1) % n
        f = bm.faces.new((A[i], A[j], B[j], B[i]))
        f.material_index = OUTB if j != 0 else RIM


def hull_object(name, H, x_tr0, x_tr1, x_bow0, x_bow1, n_shell, n_bow, crown, slots, kmap, bands=None, band_mats=None):
    """shell + bow block + transom in one object. kmap: face kind -> material index. bands: z cuts; outer faces get
    band_mats[i] by face centre z"""
    bm, uvl = L.bm_new()
    build_shell(bm, H, lin(x_tr1, x_bow0, n_shell))
    build_bow(bm, H, lin(x_bow0, x_bow1, n_bow), crown)
    build_transom(bm, H, x_tr0, x_tr1)
    if bands:
        for z in bands:
            geom = list(bm.verts) + list(bm.edges) + list(bm.faces)
            bmesh.ops.bisect_plane(bm, geom=geom, dist=1e-6, plane_co=(0, 0, z), plane_no=(0, 0, 1))
    for f in bm.faces:
        k = f.material_index
        if k == OUTB and bands:
            zc = f.calc_center_median().z
            idx = sum(1 for z in bands if zc > z)
            f.material_index = band_mats[idx]
        else:
            f.material_index = kmap[k]
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    L.bm_uv_box(bm, uvl, 0)
    return L.obj_from_bm(name, bm, slots, smooth=28)


def floor_slab(name, H, x0, x1, z_top, th, slot, n=16, inset=0.002, ymax=None):
    secs = []
    for x in lin(x0, x1, n):
        wt = (H.y_in(x, z_top) or 0.05) - inset
        wb = (H.y_in(x, z_top - th) or 0.04) - inset
        if ymax:
            wt, wb = min(wt, ymax), min(wb, ymax)
        secs.append([(x, -wb, z_top - th), (x, wb, z_top - th), (x, wt, z_top), (x, -wt, z_top)])
    return L.loft(name, secs, slot, long=0)


def bottom_poly(H, x, W, z_top):
    """(y, z) outline of the inner hull bottom between y = -W..W closed at z_top (for floors / bearers)"""
    I = H.inner(x)
    K = (len(I) + 1) // 2
    pts = [(p.y, p.z) for p in I]
    out = []
    for a, b in zip(pts, pts[1:]):
        if abs(a[0]) <= W:
            out.append(a)
        for yy in (-W, W):
            if (a[0] - yy) * (b[0] - yy) < 0:
                f = (yy - a[0]) / (b[0] - a[0])
                out.append((yy, a[1] + (b[1] - a[1]) * f))
    if abs(pts[-1][0]) <= W:
        out.append(pts[-1])
    out = [p for p in out if p[1] < z_top]
    out.sort(key=lambda p: p[0])
    return out + [(out[-1][0], z_top), (out[0][0], z_top)]


def sheer_path(H, x0, x1, n, dy=0.0, dz=0.0, side=1):
    pts = []
    for x in lin(x0, x1, n):
        y, z = H.sheer(x)
        pts.append(Vector((x, side * (y + dy), z + dz)))
    return pts


def outer_path(H, x0, x1, n, dz_below_sheer, dy=0.0, side=1):
    pts = []
    for x in lin(x0, x1, n):
        ys, zs = H.sheer(x)
        z = zs - dz_below_sheer
        y = H.y_out(x, z)
        if y is None:
            y = ys
        pts.append(Vector((x, side * (y + dy), z)))
    return pts


def frame_rib(name, H, x, th, w, slot, trim=0.02):
    I = H.inner(x)
    zs = H.sheer(x)[1]
    pts = [Vector(p) for p in I]
    n = len(pts)
    offs = []
    for j in range(n):
        t = pts[min(j + 1, n - 1)] - pts[max(j - 1, 0)]
        nin = Vector((0, -t.z, t.y)).normalized()
        offs.append(pts[j] + nin * th)
    # drop the top `trim` (stay under the gunwale capping)
    outer = [(p.y, min(p.z, zs - trim)) for p in pts]
    inner = [(p.y, min(p.z, zs - trim)) for p in offs]
    poly = outer + list(reversed(inner))
    return L.extrude(name, poly, x - w / 2, x + w / 2, slot, plane="YZ", long=2)


def thwart(name, H, x, w, z_top, th, slot, embed=0.008):
    hl = min(H.y_in(x - w / 2, z_top) or 0.3, H.y_in(x + w / 2, z_top) or 0.3) + embed
    return L.box(name, (x, 0, z_top - th / 2), (w, 2 * hl, th), slot, bev=0.008, long=1)


def oval(a, b, n=12):
    return [(a * math.cos(TAU * k / n), b * math.sin(TAU * k / n)) for k in range(n)]


def d_profile(w, h, r=0.4):
    """rounded D/rect profile: a in [0, w] (outward), b in [-h/2, h/2]"""
    c = r * min(w, h / 2)
    return [(0, -h / 2), (w - c, -h / 2), (w, -h / 2 + c), (w, h / 2 - c), (w - c, h / 2), (0, h / 2)]


# ================================================================================================ rowing boat
def rb_sec(x, K=11):
    s = max(-1.0, min(1.0, x / 2.5))
    sm = -0.05
    if s >= sm:
        u = (s - sm) / (1 - sm)
        hb = 0.016 + (0.675 - 0.016) * (1 - u ** 2.1)
    else:
        u = (sm - s) / (1 + sm)
        hb = 0.43 + (0.675 - 0.43) * (1 - u ** 2.4)
    zs = 0.37 + 0.09 * s * s + 0.05 * max(0.0, s) ** 3
    zk = -0.18 + 0.03 * s * s + 0.38 * max(0.0, (s - 0.62) / 0.38) ** 2.2 + 0.07 * max(0.0, -s) ** 3
    n = 2.6 - 0.9 * max(0.0, s) ** 1.5 - 0.3 * max(0.0, -s) ** 2
    return superellipse_sec(hb, zs, zk, n, 0.05, K)


def superellipse_sec(hb, zs, zk, n, flare, K):
    fl = flare * min(1.0, hb / 0.3)
    A = hb - fl
    Hh = zs - zk
    out = []
    for j in range(K):
        th = (math.pi / 2) * j / (K - 1)
        c, si = math.cos(th), math.sin(th)
        f = 1 - c ** (2 / n) if j < K - 1 else 1.0
        y = A * (si ** (2 / n) if j else 0.0) + fl * f * f
        out.append((y, zk + Hh * f))
    return out


def rowlock(pref, x, y, z):
    st = "Lake_Fitting_Steel"
    parts = [L.box(pref + "plate", (x, y, z + 0.004), (0.10, 0.05, 0.008), st, bev=0.003),
             L.cyl(pref + "shank", (x, y, z - 0.07), (x, y, z + 0.03), 0.008, st, verts=10)]
    path = [(x + 0.038 * math.cos(a), y, z + 0.055 + 0.038 * math.sin(a))
            for a in [math.pi + math.pi * k / 10 for k in range(11)]]
    path = [(path[0][0], y, z + 0.10)] + path + [(path[-1][0], y, z + 0.10)]
    parts.append(L.tube(pref + "horn", path, 0.0065, st, verts=8, side=(0, 1, 0)))
    return parts


def rowing_boat():
    L.reset()
    W, V, ST = "Lake_Hull_Timber_Paint_White", "Lake_Hull_Timber_Varnish", "Lake_Fitting_Steel"
    H = Hull(rb_sec, 0.025)
    kmap = {OUTB: 0, INB: 1, RIM: 1, CAP0: 1, CAP1: 1, DECK: 1}
    # bow block: back cap = bulkhead (varnish), front cap = stem face (white)
    hull = hull_object("hull", H, -2.5, -2.47, 1.95, 2.5, 38, 9, 0.015, [W, V],
                       {OUTB: 0, INB: 1, RIM: 1, CAP0: 1, CAP1: 0, DECK: 1})
    parts = [hull]
    # keel strip + stem post (white, outside)
    kp = [Vector((x, 0, H.sec(x)[0][1])) for x in lin(-2.5, 2.42, 30)]
    zk1, zs1 = H.sec(2.5)[0][1], H.sheer(2.5)[1]
    kp += [Vector((2.5, 0, z)) for z in lin(zk1, zs1 - 0.01, 6)]
    kp = L.catmull(kp[::2] + [kp[-1]], 4)
    parts.append(L.sweep("keel", kp, L.rect(0.044, 0.04, 0, -0.015), W, side=(0, 1, 0), sm=40))
    for sd in (1, -1):
        # gunwale capping (varnish) over the rim; rubbing strake below the sheer (varnish)
        cp = sheer_path(H, -2.5, 2.47, 40, side=sd)
        prof = [(a * sd, b) for (a, b) in L.rect(0.058, 0.024, -0.016, 0.009)]
        parts.append(L.sweep("cap%d" % sd, cp, prof, V, sm=40))
        rp = outer_path(H, -2.5, 2.46, 40, 0.06, side=sd)
        parts.append(L.sweep("strake%d" % sd, rp, [(a * sd, b) for (a, b) in d_profile(0.024, 0.045)], V, sm=50))
        # riser (thwart support) along the inside
        zr = 0.155
        rpts = []
        for x in lin(-2.2, 1.75, 24):
            y = H.y_in(x, zr)
            rpts.append(Vector((x, sd * y, zr)))
        parts.append(L.sweep("riser%d" % sd, rpts, [(a * sd, b) for (a, b) in L.rect(0.022, 0.05, -0.011, -0.025)],
                             V, sm=40))
    # frames (steam-bent ribs) every ~0.4 m
    for i, x in enumerate(lin(-2.2, 1.8, 11)):
        parts.append(frame_rib("rib%d" % i, H, x, 0.018, 0.032, V))
    # floors (bearers) + floorboards
    zfb = -0.085
    for i, x in enumerate(lin(-1.6, 1.4, 6)):
        parts.append(L.extrude("floor%d" % i, bottom_poly(H, x + 0.04, 0.32, zfb - 0.02), x + 0.025, x + 0.055, V,
                               plane="YZ", long=1))
    for yc in (0.0, 0.12, -0.12, 0.24, -0.24):
        xs = [x for x in lin(-1.75, 1.55, 120) if (H.y_in(x, zfb - 0.02) or 0) > abs(yc) + 0.05]
        if xs:
            parts.append(L.box2("slat", xs[0], xs[-1], yc - 0.045, yc + 0.045, zfb - 0.02, zfb, V, bev=0.004))
    # thwarts (2 rowing stations) + stern seat
    for x in (-0.6, 0.75):
        parts.append(thwart("thwart", H, x, 0.24, 0.185, 0.03, V))
    parts.append(thwart("stern_seat", H, -2.12, 0.5, 0.17, 0.03, V))
    for sd in (1, -1):      # stern seat side benches: follow the narrowing hull (lofted)
        secs = []
        for x in lin(-2.3, -1.6, 6):
            yt, yb = H.y_in(x, 0.17) + 0.006, H.y_in(x, 0.14) + 0.006
            w = 0.16
            secs.append([(x, sd * (yb - w), 0.14), (x, sd * yb, 0.14), (x, sd * yt, 0.17), (x, sd * (yt - w), 0.17)])
        parts.append(L.loft("side_bench", secs, V, long=0))
    # rowlocks: 0.4 m aft of each thwart, on the capping
    for xr in (-1.0, 0.35):
        ys, zs = H.sheer(xr)
        for sd in (1, -1):
            parts += rowlock("rl", xr, sd * (ys - 0.016), zs + 0.024)
    # stem band + painter eye (steel)
    sp = [Vector((2.535, 0, z)) for z in lin(zk1 + 0.06, zs1 - 0.005, 6)]
    parts.append(L.sweep("stemband", sp, L.rect(0.016, 0.007, 0, -0.0025), ST, side=(0, 1, 0)))
    parts.append(L.torus("eye", 0.025, 0.006, ST, M=Matrix.Translation((2.54, 0, zs1 - 0.08)) @ Euler(
        (math.pi / 2, 0, 0)).to_matrix().to_4x4(), verts=12, minor=6))
    return L.finish("RowingBoat", parts, "design waterline (0.18 above the keel bottom) at mid-length on the "
                    "centreline; place the pivot at the water level to float it",
                    notes="5.0 m club touring rowing boat, bow toward +X, symmetric about XZ. Shell 2.5 cm (true normal "
                          "thickness) white outside / varnished inside, small foredeck, transom, keel + stem post, "
                          "gunwale capping, rubbing strakes, 11 ribs, risers, floors + 5 floorboards, 2 thwarts at "
                          "x -0.6 / +0.75, stern seat + side benches, 2 pairs of steel rowlocks at x -1.0 / +0.35. "
                          "Separate closed parts overlap (a fracture-friendly assembly of solids).")


# ================================================================================================ dinghy
def dn_sec(x, K=11):
    s = max(-1.0, min(1.0, x / 2.1))
    sm = -0.1
    if s >= sm:
        u = (s - sm) / (1 - sm)
        hb = 0.02 + (0.80 - 0.02) * (1 - u ** 2.0)
    else:
        u = (sm - s) / (1 + sm)
        hb = 0.62 + (0.80 - 0.62) * (1 - u ** 2.2)
    zs = 0.36 + 0.06 * s * s + 0.06 * max(0.0, s) ** 2
    zk = -0.15 + 0.03 * s * s + 0.30 * max(0.0, (s - 0.55) / 0.45) ** 2.0 + 0.07 * max(0.0, -s) ** 2
    n = 3.2 - 1.4 * max(0.0, s) ** 1.4 - 0.2 * max(0.0, -s) ** 2
    return superellipse_sec(hb, zs, zk, n, 0.08, K)


def dinghy():
    L.reset()
    G, AL, SC, ST = "Lake_Hull_GRP_Plastic_White", "Lake_Mast_Aluminium", "Lake_Sail_Canvas", "Lake_Fitting_Steel"
    H = Hull(dn_sec, 0.02)
    crown = 0.04
    hull = hull_object("hull", H, -2.1, -2.08, 0.6, 2.1, 30, 14, crown, [G],
                       {OUTB: 0, INB: 0, RIM: 0, CAP0: 0, CAP1: 0, DECK: 0})
    parts = [hull]
    for sd in (1, -1):
        sp = sheer_path(H, -2.1, 0.64, 30, side=sd)
        parts.append(L.sweep("sidedeck%d" % sd, sp, [(a * sd, b) for (a, b) in L.rect(0.235, 0.022, -0.105, 0.011)],
                             G, sm=35))
        cp = []
        for p in sp:
            ys, zs = H.sheer(p.x)
            cp.append(Vector((p.x, sd * (ys - 0.215), zs)))
        parts.append(L.sweep("coaming%d" % sd, cp, [(a * sd, b) for (a, b) in L.rect(0.014, 0.085, -0.007, -0.012)],
                             G, sm=35))
        parts.append(L.sweep("rub%d" % sd, outer_path(H, -2.1, 2.08, 40, 0.012, side=sd),
                             [(a * sd, b) for (a, b) in d_profile(0.018, 0.03)], G, sm=50))
    zf = -0.07
    parts.append(floor_slab("sole", H, -1.95, 0.55, zf, 0.02, G))
    parts.append(floor_slab("stern_tank", H, -2.075, -1.72, 0.17, 0.15, G))
    # centreboard case + board handle, thwart
    parts.append(L.box2("cb_case", -0.25, 0.85, -0.035, 0.035, zf - 0.01, 0.2, G, bev=0.012))
    parts.append(L.box2("cb_top", 0.0, 0.25, -0.012, 0.012, 0.2, 0.26, G, bev=0.006))
    parts.append(thwart("thwart", H, 0.25, 0.22, 0.2, 0.03, G))
    # mast (deck-stepped at x 0.78, raked aft 2 deg)
    xm = 0.78
    zm0 = H.sheer(xm)[1] + crown - 0.005
    rake = math.radians(2.0)
    mlen = 6.2
    top = Vector((xm - mlen * math.sin(rake), 0, zm0 + mlen * math.cos(rake)))
    base = Vector((xm, 0, zm0))
    mast_pt = lambda h: base.lerp(top, h / mlen)
    mpts = [mast_pt(h) for h in lin(0, mlen, 14)]
    parts.append(L.sweep("mast", mpts, oval(0.028, 0.036, 14), AL,
                         scale=lambda t: 1.0 if t < 0.75 else 1.0 - 0.38 * (t - 0.75) / 0.25, sm=50))
    parts.append(L.box("mast_step", (xm, 0, zm0 + 0.01), (0.12, 0.09, 0.03), ST, bev=0.006))
    parts.append(L.box("masthead", top + Vector((0, 0, 0.02)), (0.07, 0.04, 0.06), AL, bev=0.008))
    # boom with the mainsail furled on top, gooseneck, topping lift, mainsheet
    zg = zm0 + 0.95
    b0 = mast_pt(0.95 / math.cos(rake)) + Vector((-0.045, 0, 0))
    b1 = Vector((-1.78, 0, zg + 0.10))
    parts.append(L.sweep("boom", [b0.lerp(b1, t) for t in lin(0, 1, 8)], oval(0.024, 0.04, 12), AL, sm=50))
    parts.append(L.box("gooseneck", b0 + Vector((0.025, 0, 0)), (0.06, 0.05, 0.05), ST, bev=0.008))
    spts, n = [], 36
    rad = lambda t: (0.05 + 0.065 * math.sin(math.pi * min(1.0, t * 1.15)) ** 0.6) * (
        1 + 0.05 * math.sin(t * 23.0) + 0.025 * math.sin(t * 61.0))
    for t in lin(0.02, 0.93, n):
        p = b0.lerp(b1, t)
        spts.append(p + Vector((0, 0, 0.035 + rad(t) * 1.05)))
    parts.append(L.sweep("sail_furled", spts, L.circle(1.0, 12), SC,
                         scale=lambda t: (rad(0.02 + 0.91 * t) * 0.85, rad(0.02 + 0.91 * t) * 1.05), sm=60))
    for t in (0.2, 0.42, 0.64, 0.84):
        p = b0.lerp(b1, t)
        r = rad(t)
        zb, zt_ = p.z - 0.046, p.z + 0.035 + 2.1 * r + 0.005
        c = Vector((p.x, 0, (zb + zt_) / 2))
        ring = [c + Vector((0, (r * 0.85 + 0.007) * math.cos(a), (zt_ - zb) / 2 * math.sin(a)))
                for a in lin(0, TAU, 17)[:-1]]
        parts.append(L.tube("tie", ring, 0.006, SC, verts=6, closed=True))
    parts.append(L.tube("topping_lift", [top + Vector((-0.02, 0, 0)), b1 + Vector((0.02, 0, 0.03))], 0.0025, SC,
                        verts=6))
    zt = H.sheer(-2.08)[1]
    parts.append(L.tube("mainsheet", [b1 + Vector((0.05, 0, -0.03)), Vector((-1.95, 0, zt + 0.06))], 0.004, SC,
                        verts=6))
    ytr = H.sheer(-2.0)[0] - 0.03
    parts.append(L.box("traveller", (-2.0, 0, H.sheer(-2.0)[1] + 0.035), (0.06, 2 * ytr, 0.03), ST, bev=0.006))
    # forestay + furled jib, shrouds, chainplates
    hounds = mast_pt(4.7)
    zs_b = H.sheer(2.06)[1]
    stem = Vector((2.06, 0, zs_b + crown * 0.5))
    parts.append(L.tube("forestay", [stem, hounds + Vector((0.03, 0, 0))], 0.0025, ST, verts=6))
    jr = lambda t: (0.03 - 0.021 * t) * (1 + 0.08 * math.sin(t * 37.0))
    jp = [stem.lerp(hounds, t) for t in lin(0.035, 0.8, 24)]
    parts.append(L.sweep("jib_furled", jp, L.circle(1.0, 10), SC, scale=lambda t: jr(t), sm=60))
    parts.append(L.cyl("drum", stem.lerp(hounds, 0.01), stem.lerp(hounds, 0.035), 0.035, ST, verts=12))
    for sd in (1, -1):
        xc = 0.5
        ys, zs = H.sheer(xc)
        cpnt = Vector((xc, sd * (ys + 0.006), zs + 0.02))
        parts.append(L.tube("shroud", [cpnt, hounds + Vector((0, sd * 0.02, 0))], 0.0025, ST, verts=6))
        parts.append(L.box("chainplate", (xc, sd * (ys + 0.006), zs - 0.02), (0.03, 0.008, 0.1), ST, bev=0.002))
    # rudder (transom-hung, blade kicked up), tiller + extension, gudgeons
    xr = -2.15
    parts.append(L.box2("rudder_head", xr - 0.045, xr + 0.035, -0.032, 0.032, -0.02, 0.52, AL, bev=0.01))
    ang = math.radians(-28)
    blade_c = Vector((xr - 0.03 - 0.30 * math.cos(ang), 0, 0.05 - 0.30 * math.sin(ang)))
    parts.append(L.box("rudder_blade", blade_c, (0.62, 0.024, 0.23), G, bev=0.011, rot=(0, -ang, 0)))
    for zz in (0.05, 0.3):
        parts.append(L.box("gudgeon", (-2.115, 0, zz), (0.05, 0.05, 0.03), ST, bev=0.004))
    parts.append(L.box2("tiller", xr - 0.02, -1.15, -0.018, 0.018, 0.47, 0.51, AL, bev=0.008))
    parts.append(L.tube("tiller_ext", [(-1.17, 0, 0.515), (-0.62, 0, 0.50)], 0.009, AL, verts=8))
    parts.append(L.torus("bow_eye", 0.022, 0.005, ST, M=Matrix.Translation((2.115, 0, H.sec(2.1)[0][1] + 0.12)) @
                         Euler((math.pi / 2, 0, 0)).to_matrix().to_4x4(), verts=12, minor=6))
    return L.finish("Dinghy", parts, "design waterline (0.15 above the keel bottom) at hull mid-length on the "
                    "centreline; place the pivot at the water level to float it",
                    notes="4.2 m GRP sailing dinghy, bow toward +X, symmetric about XZ. Hull shell 2 cm with side decks, "
                          "coamings, foredeck, sole, stern tank, centreboard case (board raised), thwart. Deck-stepped "
                          "6.2 m aluminium mast (raked 2 deg aft), boom with the mainsail furled on it + 4 sail ties, "
                          "jib furled on the forestay, shrouds, topping lift, mainsheet. Transom-hung rudder with the "
                          "blade kicked up (raised aft, nothing below the keel), tiller + extension.")


# ================================================================================================ launch
def ln_sec(x):
    s = max(-1.0, min(1.0, x / 3.75))
    sm = -0.15
    if s >= sm:
        u = (s - sm) / (1 - sm)
        hb = 0.03 + (1.28 - 0.03) * (1 - u ** 2.4)
    else:
        u = (sm - s) / (1 + sm)
        hb = 1.14 + (1.28 - 1.14) * (1 - u ** 2.5)
    zs = 1.05 + 0.05 * s * s + 0.21 * max(0.0, s) ** 2.2
    zk = -0.35 + 0.02 * s * s + 1.05 * max(0.0, (s - 0.45) / 0.55) ** 2.3
    beta = math.radians(19 + 3 * s + 30 * max(0.0, s) ** 2.5)
    yc = hb * (0.84 - 0.10 * max(0.0, s))
    zc = zk + yc * math.tan(beta)
    cf = min(0.05, 0.3 * (hb - yc))
    pts = [(0.0, zk)]
    for t in (0.2, 0.4, 0.6, 0.8):
        pts.append((yc * t, zk + (zc - zk) * t - 0.03 * math.sin(math.pi * t) * min(1.0, hb / 0.6)))
    pts.append((yc, zc))
    pts.append((yc + cf, zc + 0.006))
    y0, z0 = yc + cf, zc + 0.006
    for t in (1 / 6, 2 / 6, 3 / 6, 4 / 6, 5 / 6, 1.0):
        pts.append((y0 + (hb - y0) * t + 0.02 * math.sin(math.pi * t) * min(1.0, hb / 0.6), z0 + (zs - z0) * t))
    return pts


def launch():
    L.reset()
    NV, SP, WH = "Lake_Hull_GRP_Plastic_Navy", "Lake_Hull_GRP_Plastic_Stripe", "Lake_Hull_GRP_Plastic_White"
    GL, RS, FR, EG = "Lake_Glass_Window", "Lake_Rail_Steel", "Lake_Fender_Rubber", "Lake_Engine_Plastic_Grey"
    H = Hull(ln_sec, 0.03)
    crown = 0.05
    bands = (0.48, 0.60)
    hull = hull_object("hull", H, -3.75, -3.70, 2.6, 3.75, 44, 14, crown, [NV, SP, WH],
                       {INB: 2, RIM: 2, CAP0: 2, CAP1: 2, DECK: 2}, bands=bands, band_mats=(0, 1, 2))
    parts = [hull]
    zsole = 0.38
    parts.append(floor_slab("sole", H, -3.695, 2.595, zsole, 0.05, WH, n=24))
    for sd in (1, -1):
        sp = sheer_path(H, -3.75, 3.72, 44, side=sd)
        parts.append(L.sweep("gunwale%d" % sd, sp, [(a * sd, b) for (a, b) in L.rect(0.135, 0.035, -0.0525, 0.0175)],
                             WH, sm=35))
        parts.append(L.sweep("rubrail%d" % sd, outer_path(H, -3.75, 3.72, 44, 0.07, side=sd),
                             [(a * sd, b) for (a, b) in d_profile(0.045, 0.065, 0.5)], FR, sm=50))
    # low rail all round (stanchions + continuous top tube)
    rh = lambda x: 0.27 + 0.10 * max(0.0, x / 3.75)
    rail = []
    for x in lin(-3.55, 3.15, 22):
        ys, zs = H.sheer(x)
        rail.append(Vector((x, -(ys - 0.06), zs + 0.035 + rh(x))))
    xb = 3.45
    rail.append(Vector((xb, 0, H.sheer(xb)[1] + crown + rh(xb))))
    rail += [Vector((p.x, -p.y, p.z)) for p in reversed(rail[:-1])]
    rail = L.catmull(rail, 3)
    parts.append(L.tube("rail", rail, 0.0135, RS, verts=10))
    for x in (-3.5, -2.7, -1.9, -1.1, -0.3, 0.5, 1.3, 2.1, 2.8):
        ys, zs = H.sheer(x)
        for sd in (1, -1):
            p0 = Vector((x, sd * (ys - 0.06), zs + 0.035))
            parts.append(L.tube("stanchion", [p0, p0 + Vector((0, 0, rh(x)))], 0.011, RS, verts=8))
            parts.append(L.cyl("base", p0, p0 + Vector((0, 0, 0.012)), 0.03, RS, verts=10))
    # fenders hanging over the side + lines
    for x in (-2.3, -0.8, 0.9):
        ys, zs = H.sheer(x)
        top = zs - 0.03
        ymax = max(H.y_out(x, z) or ys for z in lin(top - 0.55, top, 6))
        for sd in (1, -1):
            yc = sd * (ymax + 0.108)
            prof = [(0, -0.275), (0.05, -0.266), (0.085, -0.238), (0.1, -0.19), (0.1, 0.19), (0.085, 0.238),
                    (0.05, 0.266), (0, 0.275)]
            parts.append(L.lathe("fender", prof, FR, verts=16, M=Matrix.Translation((x, yc, top - 0.275)), sm=60))
            parts.append(L.tube("fline", [(x, yc, top - 0.01), (x, sd * (ys + 0.03), zs + 0.05),
                                          (x, sd * (ys - 0.06), zs + 0.035 + rh(x) * 0.6)], 0.006, FR, verts=6))
    # centre console with windscreen, wheel, screen (block designed on a 0.25 sole, lifted by dz below)
    zb = 0.25
    n0 = len(parts)
    xc0, xc1, yc = -0.25, 0.55, 0.45
    con = [(xc0, zb), (xc1, zb), (xc1, 1.0), (0.38, 1.14), (-0.02, 1.16), (xc0, 1.02)]
    parts.append(L.extrude("console", con, -yc, yc, WH, plane="XZ", bev=0.03, seg=3))
    # windscreen: front pane raked aft + two side panes, framed with a steel top tube
    f0, f1 = Vector((0.462, 0, 1.072)), Vector((0.24, 0, 1.55))
    up = (f1 - f0).normalized()
    parts.append(L.panel("ws_front", L.rrect(0.88, (f1 - f0).length, 0.04, 3), 0.012, GL,
                         M=L.frame_matrix((f0 + f1) / 2, (0, 1, 0), up, None), bev=0.002))
    for sd in (1, -1):
        a = Vector((0.43, sd * 0.44, 1.10))
        b = Vector((0.0, sd * 0.45, 1.14))
        c = Vector((0.06, sd * 0.45, 1.42))
        d = Vector((0.25, sd * 0.44, 1.55))
        xa = (b - a).normalized()
        zz = Vector((0, sd, 0))
        ya = zz.cross(xa).normalized() * (1 if sd > 0 else -1)
        if ya.z < 0:
            ya = -ya
        loc = [((p - a).dot(xa), (p - a).dot(ya)) for p in (a, b, c, d)]
        parts.append(L.panel("ws_side", loc, 0.012, GL, M=L.frame_matrix(a, xa, ya, xa.cross(ya)), bev=0.002))
    parts.append(L.tube("ws_frame", [(0.06, -0.455, 1.42), (0.25, -0.45, 1.555), (0.25, 0.45, 1.555),
                                     (0.06, 0.455, 1.42)], 0.012, RS, verts=8))
    parts.append(L.panel("screen", L.rrect(0.34, 0.16, 0.02, 2), 0.02, GL,
                         M=L.frame_matrix(Vector((-0.115, 0, 1.092)), (0, -1, 0), (0.23, 0, 0.14), None), bev=0.004))
    wc = Vector((-0.33, 0, 0.98))
    wn = Vector((-math.cos(math.radians(35)), 0, math.sin(math.radians(35))))
    Mw = L.frame_matrix(wc, (0, 1, 0), wn.cross(Vector((0, 1, 0))).normalized() * -1, wn)
    parts.append(L.torus("wheel", 0.17, 0.014, EG, M=Mw, verts=28, minor=8))
    for a in (0, TAU / 3, 2 * TAU / 3):
        d = Mw.to_3x3() @ Vector((math.cos(a) * 0.165, math.sin(a) * 0.165, 0))
        parts.append(L.tube("spoke", [wc, wc + d], 0.009, RS, verts=6))
    parts.append(L.cyl("helm_shaft", wc, wc - wn * 0.12, 0.025, RS, verts=10))
    parts.append(L.box("throttle", (-0.18, 0.33, 1.08), (0.12, 0.08, 0.1), EG, bev=0.015))
    parts.append(L.tube("throttle_lever", [(-0.18, 0.33, 1.1), (-0.24, 0.33, 1.25)], 0.01, RS, verts=6))
    # T-top on 4 bent legs, roof with beacon, radar dome, antenna
    zr = 2.28
    for (x0, x1) in ((0.62, 0.72), (-0.36, -0.48)):
        for sd in (1, -1):
            pts = L.catmull([(x0, sd * 0.5, zb), (x0, sd * 0.5, 1.2), (x1, sd * 0.7, 1.95), (x1, sd * 0.72, zr)], 5)
            parts.append(L.tube("ttop_leg", pts, 0.025, RS, verts=10))
            parts.append(L.cyl("ttop_foot", (x0, sd * 0.5, zb), (x0, sd * 0.5, zb + 0.015), 0.055, RS,
                               verts=12))
    parts.append(L.box2("roof", -0.85, 1.05, -0.86, 0.86, zr, zr + 0.08, WH, bev=0.03, seg=3))
    parts.append(L.cyl("beacon", (0.55, 0, zr + 0.08), (0.55, 0, zr + 0.2), 0.065, GL, verts=16, bev=0.01))
    parts.append(L.cyl("beacon_base", (0.55, 0, zr + 0.08), (0.55, 0, zr + 0.1), 0.08, EG, verts=16))
    parts.append(L.lathe("radar", [(0, 0), (0.25, 0), (0.25, 0.14), (0.2, 0.19), (0, 0.2)], WH, verts=24,
                         M=Matrix.Translation((-0.25, 0, zr + 0.08))))
    parts.append(L.cyl("antenna", (-0.7, 0.62, zr + 0.08), (-0.7, 0.62, zr + 1.2), 0.012, RS, r1=0.005, verts=8))
    # leaning post + forward cooler seat (grey cushions)
    parts.append(L.box2("lean_post", -1.25, -0.85, -0.42, 0.42, zb, 0.92, WH, bev=0.03, seg=3))
    parts.append(L.box2("lean_cushion", -1.2, -0.92, -0.4, 0.4, 0.92, 1.1, EG, bev=0.04, seg=3))
    parts.append(L.box2("cooler", 0.95, 1.65, -0.42, 0.42, zb, 0.68, WH, bev=0.03, seg=3))
    parts.append(L.box2("cooler_cushion", 0.98, 1.62, -0.4, 0.4, 0.68, 0.76, EG, bev=0.035, seg=3))
    for o in parts[n0:]:
        o.location.z += zsole - zb
    # stern bracket pod + swim platform, outboard engine
    parts.append(L.box2("bracket", -4.15, -3.74, -0.56, 0.56, -0.05, 0.40, NV, bev=0.04, seg=3))
    parts.append(L.box2("platform", -4.2, -3.74, -0.6, 0.6, 0.40, 0.44, WH, bev=0.015))
    parts.append(L.box2("mount", -4.24, -4.14, -0.18, 0.18, 0.18, 0.62, RS, bev=0.01))
    parts.append(L.box2("cowling", -4.78, -4.2, -0.25, 0.25, 0.62, 1.24, EG, bev=0.09, seg=4))
    parts.append(L.box2("midsection", -4.52, -4.22, -0.14, 0.14, 0.12, 0.66, EG, bev=0.035, seg=3))
    parts.append(L.box2("leg", -4.47, -4.27, -0.07, 0.07, -0.34, 0.16, EG, bev=0.03, seg=3))
    parts.append(L.box2("cav_plate", -4.64, -4.24, -0.17, 0.17, -0.32, -0.295, EG, bev=0.01))
    parts.append(L.lathe("gearcase", [(0, -0.2), (0.035, -0.19), (0.06, -0.12), (0.062, 0.0), (0.05, 0.08),
                                      (0.04, 0.1), (0, 0.1)], EG, verts=16,
                         M=Matrix.Translation((-4.4, 0, -0.44)) @ Euler((0, math.pi / 2, 0)).to_matrix().to_4x4()))
    parts.append(L.box2("skeg", -4.42, -4.3, -0.014, 0.014, -0.68, -0.43, EG, bev=0.01))
    parts.append(L.cyl("prop_hub", (-4.5, 0, -0.44), (-4.62, 0, -0.44), 0.042, RS, r1=0.03, verts=12))
    for k in range(3):
        a = TAU * k / 3
        c = Vector((-4.55, 0.108 * math.cos(a), -0.44 + 0.108 * math.sin(a)))
        b = L.box("blade", (0, 0, 0), (0.07, 0.006, 0.17), RS, bev=0.003)
        L.xform(b, Matrix.Translation(c) @ Matrix.Rotation(a - math.pi / 2, 4, "X") @ Matrix.Rotation(0.45, 4, "Z"))
        parts.append(b)
    # cleats
    for x in (-3.4, 0.0, 3.2):
        ys, zs = H.sheer(x)
        for sd in (1, -1):
            yy = sd * (ys - 0.05)
            parts.append(L.box("cleat_base", (x, yy, zs + 0.045), (0.06, 0.03, 0.02), RS, bev=0.006))
            parts.append(L.box("cleat_horn", (x, yy, zs + 0.065), (0.2, 0.024, 0.02), RS, bev=0.008))
    return L.finish("Launch", parts, "design waterline (0.35 above the keel bottom) at hull mid-length (7.5 m hull, "
                    "x -3.75..3.75) on the centreline; place the pivot at the water level to float it",
                    notes="7.5 m patrol launch, bow toward +X, symmetric about XZ. Deep-V hull (3 cm shell) navy below "
                          "z 0.48, plain yellow stripe z 0.48-0.60, white topsides above (no lettering). Foredeck, "
                          "self-draining sole at z 0.38, gunwale cap, black rub rail, continuous low rail on "
                          "stanchions, 3 fenders per side, centre console with glass windscreen, wheel, screen, "
                          "T-top roof (beacon = Lake_Glass_Window, radar dome, antenna), leaning post + cooler seat, "
                          "stern bracket pod with swim platform and outboard (leg/skeg to z -0.68 below the waterline; "
                          "overall length incl. engine ~8.5 m).")
