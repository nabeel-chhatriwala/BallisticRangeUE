# W14 KIT props: street furniture (bench, bollards, bin, lamps, barriers, flagpoles, signs, planter, cabinet, fountain).
#   blender -b --factory-startup -t 8 --python props_street.py -- <prop> [<prop> ...]   (or "all")
# Procedural (props_lib). Frame: metres, z up, length +x, front -y. Wall props use a custom pivot (see notes).
import sys, os, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import props_lib as PL
from props_lib import *
import bpy, bmesh
from mathutils import Vector, Matrix, Euler

TAU = 2 * math.pi
PI = math.pi


def R():
    reset()
    PL._img_cache.clear()


# ------------------------------------------------------------------------------------------------ local helpers
def catmull(pts, n=8):
    """Catmull-Rom samples through pts (2D or 3D tuples), n per segment"""
    P = [Vector(p) for p in pts]
    if len(P) < 3:
        return [tuple(p) for p in P]
    ext = [P[0] + (P[0] - P[1])] + P + [P[-1] + (P[-1] - P[-2])]
    out = []
    for i in range(1, len(ext) - 2):
        p0, p1, p2, p3 = ext[i - 1], ext[i], ext[i + 1], ext[i + 2]
        for k in range(n):
            t = k / n
            out.append(0.5 * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t
                              + (-p0 + 3 * p1 - 3 * p2 + p3) * t * t * t))
    out.append(P[-1])
    return [tuple(v) for v in out]


def ribbon(name, pts, w, x0, x1, m, bev=0.005, seg=2, w1=None, smooth_sides=True):
    """2D polyline pts [(y, z)] offset +-w/2 (tapering to w1) into an outline, extruded along x from x0 to x1:
    cast-iron frame members, scrolls, brackets"""
    P = [Vector(p) for p in pts]
    n = len(P)
    Lf, Rt = [], []
    for i in range(n):
        if i == 0:
            d = P[1] - P[0]
        elif i == n - 1:
            d = P[-1] - P[-2]
        else:
            d = (P[i + 1] - P[i]).normalized() + (P[i] - P[i - 1]).normalized()
        d = d.normalized()
        nr = Vector((-d.y, d.x))
        s = 1.0
        if 0 < i < n - 1:
            a = (P[i] - P[i - 1]).normalized()
            s = 1.0 / max(0.6, nr.dot(Vector((-a.y, a.x))))
        ww = w if w1 is None else w + (w1 - w) * i / (n - 1)
        Lf.append(P[i] + nr * ww / 2 * s); Rt.append(P[i] - nr * ww / 2 * s)
    poly = Lf + Rt[::-1]
    bm = bmesh.new()
    a = [bm.verts.new((x0, p.x, p.y)) for p in poly]
    b = [bm.verts.new((x1, p.x, p.y)) for p in poly]
    N = len(poly)
    bm.faces.new(a); bm.faces.new(b[::-1])
    for i in range(N):
        j = (i + 1) % N
        bm.faces.new((a[i], a[j], b[j], b[i]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    ob = PL._obj(name, bm, m)
    if smooth_sides:
        smooth(ob, 40)
    return bevel(ob, bev, seg, angle=40)


def lathe2(name, prof, m, verts=32, rot=0.0, rfun=None, closed=False, caps=True, bev=0.0, seg=2, sm=40,
           mats=None, matfun=None):
    """surface of revolution around z. prof [(r, z)] bottom->top (r=0 closes). rot: start angle. rfun(r, z, ang)
    modulates the radius (flutes). closed=True joins the last ring to the first (torus-like sections)."""
    bm = bmesh.new()
    rings = []
    for (r, z) in prof:
        if r <= 1e-7:
            rings.append([bm.verts.new((0, 0, z))]); continue
        ring = []
        for i in range(verts):
            a = rot + TAU * i / verts
            rr = rfun(r, z, a) if rfun else r
            ring.append(bm.verts.new((rr * math.cos(a), rr * math.sin(a), z)))
        rings.append(ring)
    pairs = list(zip(rings, rings[1:]))
    if closed:
        pairs.append((rings[-1], rings[0]))
    for ra, rb in pairs:
        if len(ra) == 1 and len(rb) == 1:
            continue
        for i in range(verts):
            j = (i + 1) % verts
            if len(ra) == 1:
                bm.faces.new((ra[0], rb[i], rb[j]))
            elif len(rb) == 1:
                bm.faces.new((ra[i], ra[j], rb[0]))
            else:
                bm.faces.new((ra[i], ra[j], rb[j], rb[i]))
    if caps and not closed:
        if len(rings[0]) > 1:
            bm.faces.new(list(reversed(rings[0])))
        if len(rings[-1]) > 1:
            bm.faces.new(rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if mats and matfun:
        for f in bm.faces:
            f.material_index = matfun(f.calc_center_median())
    ob = PL._obj(name, bm, None)
    for mm in (mats or [m]):
        ob.data.materials.append(mm)
    if sm:
        smooth(ob, sm)
    if bev > 0:
        bevel(ob, bev, seg, angle=30)
    return ob


def sq(h):
    """radius of a 4-vert lathe ring (rot 45 deg) with half-size h"""
    return h * math.sqrt(2)


def torus(name, R_, r, m, c=(0, 0, 0), rot=(0, 0, 0), verts=24, minor=8):
    prof = [(R_ + r * math.cos(TAU * k / minor), r * math.sin(TAU * k / minor)) for k in range(minor)]
    ob = lathe2(name, prof, m, verts=verts, closed=True, caps=False, sm=60)
    ob.rotation_euler = rot
    ob.location = c
    return ob


def ring_band(name, r0, r1, z0, z1, m, verts=32, bev=0.0):
    """flat ring (washer / band) between radii r0 < r1, z0..z1"""
    return lathe2(name, [(r0, z0), (r1, z0), (r1, z1), (r0, z1)], m, verts=verts, closed=True, caps=False, sm=30,
                  bev=bev)


def sub_box(ob, c, s, rot=None):
    """boolean difference with a box (applied immediately)"""
    cut = boxc("_cut", c, s, None, bev=0)
    cut.modifiers.clear()
    if rot:
        cut.rotation_euler = rot
    bpy.context.view_layer.update()
    for md_ in list(ob.modifiers):          # booleans first; the caller re-adds any bevel afterwards
        ob.modifiers.remove(md_)
    md = ob.modifiers.new("bool", "BOOLEAN")
    md.operation = "DIFFERENCE"; md.object = cut
    try:
        md.solver = "EXACT"
    except Exception:
        pass
    apply_mods(ob)
    bpy.data.objects.remove(cut, do_unlink=True)
    return ob


def pivot_patch(fn):
    """replace props_lib.ground (used by finish) for one prop: fn(ob) puts the pivot where it belongs"""
    PL.ground = fn


_ground_default = PL.ground


def ground_wall(ob):
    """x: bounds centre, y: wall plane (max y of the bounds) -> 0, z: min z -> 0"""
    mn, mx = bounds(ob)
    ob.data.transform(Matrix.Translation(Vector((-(mn.x + mx.x) / 2, -mx.y, -mn.z))))
    return ob


def fin(name, objs, notes="", tri_budget=60000, extra=None):
    ob = finish(name, objs, source="procedural (Blender, props_street.py)", licence="n/a (procedural)",
                author="", notes=notes, tri_budget=tri_budget, extra=extra)
    PL.ground = _ground_default
    return ob


# ------------------------------------------------------------------------------------------------ materials
def m_iron():
    # old-town painted cast iron: near-black green paint over the rust texture
    return mat("Steel_CastIron", (0.05, 0.06, 0.055), 0.5, 0.0, tex="green_metal_rust", tint=(0.33, 0.33, 0.42))


def m_wood():
    return mat("Wood_Hardwood", (0.3, 0.18, 0.1), 0.6, 0.0, tex="Wood060", uv_scale=1.0)


def m_granite():
    return mat("Stone_Granite", (0.55, 0.55, 0.55), 0.8, 0.0, tex="Granite002B", uv_scale=1.6)


def m_galv():
    return mat("Steel_Galvanised", (0.62, 0.63, 0.64), 0.42, 1.0)


def m_stainless():
    return mat("Steel_Stainless", (0.72, 0.72, 0.73), 0.28, 1.0)


def m_chrome():
    return mat("Steel_Chrome", (0.9, 0.9, 0.92), 0.08, 1.0)


def m_bolt():
    return mat("Steel_Bolts", (0.45, 0.45, 0.46), 0.45, 1.0)


def m_anthracite():
    return mat("Steel_PaintedAnthracite", (0.06, 0.065, 0.07), 0.45, 0.0, tex="green_metal_rust",
               tint=(0.62, 0.55, 0.88))


def m_brass():
    return mat("Steel_Brass", (0.78, 0.58, 0.3), 0.3, 1.0)


def m_lantern_glass():
    return mat("Light_LanternGlass", (0.95, 0.88, 0.72), 0.08, 0.0, emission=(1.0, 0.78, 0.48), emit_strength=2.0)


# ------------------------------------------------------------------------------------------------ props
def p_bench():
    R()
    iron, wood, bolt = m_iron(), m_wood(), m_bolt()
    parts = []
    FX = 0.80                                  # frame centre planes x = +-FX
    seat_rail = catmull([(-0.30, 0.385), (-0.06, 0.378), (0.16, 0.362)], 6)
    front_leg = catmull([(-0.278, 0.0), (-0.266, 0.18), (-0.256, 0.37), (-0.262, 0.50), (-0.285, 0.605)], 6)
    rear = catmull([(0.245, 0.0), (0.222, 0.15), (0.186, 0.30), (0.168, 0.39), (0.180, 0.50), (0.212, 0.62),
                    (0.250, 0.74), (0.288, 0.85)], 6)
    arm = catmull([(-0.31, 0.612), (-0.15, 0.626), (0.0, 0.636), (0.13, 0.648), (0.236, 0.668)], 6)
    brace = catmull([(-0.262, 0.10), (-0.03, 0.145), (0.215, 0.10)], 6)
    c = Vector((-0.168, 0.505))
    spiral = []
    turns = 1.55
    for k in range(48):
        t = k / 47
        a = PI + t * turns * TAU
        r = 0.068 * (1.0 - t * 0.78)
        spiral.append((c.x + r * math.cos(a), c.y - r * math.sin(a)))
    for side in (-1, 1):
        X = side * FX
        parts.append(ribbon("leg_f", front_leg, 0.046, X - 0.021, X + 0.021, iron, 0.006, w1=0.036))
        parts.append(ribbon("leg_r", rear, 0.048, X - 0.021, X + 0.021, iron, 0.006, w1=0.034))
        parts.append(ribbon("rail", seat_rail, 0.042, X - 0.019, X + 0.019, iron, 0.005))
        parts.append(ribbon("arm", arm, 0.034, X - 0.032, X + 0.032, iron, 0.008, w1=0.03))
        parts.append(ribbon("brace", brace, 0.028, X - 0.014, X + 0.014, iron, 0.004))
        parts.append(ribbon("scroll", spiral, 0.017, X - 0.012, X + 0.012, iron, 0.003, w1=0.012))
        # arm knuckle (rolled front end) + feet
        parts.append(cyl("knob", (X - 0.034, -0.31, 0.612), (X + 0.034, -0.31, 0.612), 0.024, iron, verts=20, bev=0.004))
        parts.append(box("foot_f", X - 0.03, X + 0.03, -0.315, -0.24, 0.0, 0.018, iron, 0.006))
        parts.append(box("foot_r", X - 0.03, X + 0.03, 0.21, 0.285, 0.0, 0.018, iron, 0.006))
    # tie rod between the frames
    parts.append(cyl("tie", (-FX, -0.01, 0.135), (FX, -0.01, 0.135), 0.009, bolt, verts=12))
    for side in (-1, 1):
        parts.append(cyl("nut", (side * (FX + 0.02), -0.01, 0.135), (side * (FX + 0.034), -0.01, 0.135), 0.015,
                         bolt, verts=6))
    # seat slats (4), on the rail top
    def rail_z(y):
        pts = seat_rail
        for (y0, z0), (y1, z1) in zip(pts, pts[1:]):
            if y0 <= y <= y1:
                return z0 + (z1 - z0) * (y - y0) / (y1 - y0)
        return pts[-1][1]
    slope = math.atan2(seat_rail[-1][1] - seat_rail[0][1], seat_rail[-1][0] - seat_rail[0][0])
    sw, st, gap = 0.092, 0.036, 0.024
    y = -0.318
    for i in range(4):
        yc = y + sw / 2
        zc = rail_z(yc) + 0.021 + st / 2
        s = boxc("slat", (0, yc, zc), (1.8, sw, st), wood, bev=0.009, seg=3, rot=(slope, 0, 0))
        parts.append(s)
        for side in (-1, 1):
            p = Vector((side * FX, yc, zc + st / 2 - 0.001))
            parts.append(cyl("bolt", p, p + Vector((0, 0, 0.006)), 0.009, bolt, r1=0.005, verts=10))
        y += sw + gap
    # back slats (3) on the front face of the back support
    def rear_at(z):
        for (y0, z0), (y1, z1) in zip(rear, rear[1:]):
            if z0 <= z <= z1:
                f = (z - z0) / (z1 - z0)
                return Vector((y0 + (y1 - y0) * f, z)), Vector((y1 - y0, z1 - z0)).normalized()
        return Vector(rear[-1]), Vector((0, 1))
    bw, bt = 0.088, 0.034
    for zc in (0.52, 0.635, 0.75):
        p, t = rear_at(zc)
        nrm = Vector((-t.y, t.x))            # toward the front (-y)
        q = p + nrm * (0.024 + bt / 2)
        ang = -math.atan2(t.x, t.y)
        parts.append(boxc("bslat", (0, q.x, q.y), (1.8, bt, bw), wood, bev=0.009, seg=3, rot=(ang, 0, 0)))
        for side in (-1, 1):
            b0 = Vector((side * FX, q.x + nrm.x * (bt / 2 - 0.001), q.y + nrm.y * (bt / 2 - 0.001)))
            b1 = b0 + Vector((0, nrm.x, nrm.y)) * 0.006
            parts.append(cyl("bbolt", b0, b1, 0.009, bolt, r1=0.005, verts=10))
    return fin("bench", parts, notes="cast-iron end frames (dark green paint) + 4 seat / 3 back hardwood slats, "
               "carriage bolts, tie rod. Seat height ~0.45 m.")


def p_bollard_granite():
    R()
    g = m_granite()
    h0, h1 = 0.175, 0.162
    def hz(z):
        return h0 + (h1 - h0) * z / 0.76
    prof = [(sq(h0 + 0.003), 0.0), (sq(hz(0.60)), 0.60), (sq(hz(0.60) - 0.007), 0.606), (sq(hz(0.63) - 0.007), 0.624),
            (sq(hz(0.63)), 0.63), (sq(h1), 0.76), (sq(h1 - 0.022), 0.795), (sq(0.11), 0.825), (sq(0.05), 0.845),
            (0.0, 0.85)]
    ob = lathe2("bollard", prof, g, verts=4, rot=PI / 4, sm=0)
    bevel(ob, 0.012, 3, angle=20)
    return fin("bollard_granite", [ob], tri_budget=15000,
               notes="square tapered granite bollard, incised band, chamfered pyramid top. Bury ~0 m (sits on paving).")


def p_bollard_steel():
    R()
    paint, ss = m_anthracite(), m_stainless()
    refl = mat("Plastic_ReflectiveBand", (0.86, 0.86, 0.84), 0.3, 0.0)
    r = 0.0845
    body = lathe2("tube", [(0.0, 0.0), (0.099, 0.0), (0.099, 0.010), (0.093, 0.017), (r + 0.002, 0.022), (r, 0.03),
                           (r, 0.87), (r + 0.001, 0.872), (0.0, 0.872)], paint, verts=40)
    cap = lathe2("cap", [(0.0, 0.868), (0.090, 0.868), (0.0905, 0.88), (0.0905, 0.896), (0.087, 0.902), (0.080, 0.910),
                         (0.068, 0.926), (0.050, 0.940), (0.026, 0.948), (0.0, 0.950)], ss, verts=40)
    parts = [body, cap]
    for (z0, z1) in ((0.735, 0.780), (0.795, 0.840)):
        parts.append(lathe2("band", [(r - 0.001, z0), (r + 0.0016, z0 + 0.0015), (r + 0.0016, z1 - 0.0015),
                                     (r - 0.001, z1)], refl, verts=40, caps=False))
    # small ground ring + 3 anchor bolt heads on the flange
    for k in range(3):
        a = k * TAU / 3 + 0.4
        p = Vector((0.094 * math.cos(a), 0.094 * math.sin(a), 0.010))
        parts.append(cyl("bolt", p, p + Vector((0, 0, 0.006)), 0.006, ss, verts=6))
    return fin("bollard_steel", parts, tri_budget=15000,
               notes="anthracite painted steel tube bollard (168 mm), stainless domed cap, 2 white reflective bands, "
                     "base flange with anchor bolts.")


def p_bin():
    R()
    paint = mat("Steel_BinPaint", (0.1, 0.16, 0.11), 0.45, 0.0, tex="green_metal_rust", tint=(0.55, 0.6, 0.62))
    galv, ss = m_galv(), m_stainless()
    liner_m = mat("Steel_Liner", (0.28, 0.29, 0.3), 0.55, 0.8)
    parts = []
    parts.append(lathe2("foot", [(0.0, 0.0), (0.17, 0.0), (0.17, 0.010), (0.155, 0.020), (0.07, 0.026), (0.0, 0.026)],
                        paint, verts=36))
    parts.append(lathe2("post", [(0.0, 0.02), (0.052, 0.02), (0.046, 0.04), (0.042, 0.20), (0.07, 0.225), (0.0, 0.225)],
                        paint, verts=24))
    parts.append(lathe2("tray", [(0.0, 0.22), (0.12, 0.222), (0.2, 0.238), (0.236, 0.262), (0.236, 0.29), (0.0, 0.29)],
                        paint, verts=48))
    for (z0, z1) in ((0.27, 0.31), (0.535, 0.565), (0.80, 0.84)):
        parts.append(ring_band("band", 0.221, 0.239, z0, z1, paint, verts=48, bev=0.002))
    N = 30
    for k in range(N):
        a = TAU * (k + 0.5) / N
        rr = 0.231
        for (z0, z1) in ((0.31, 0.535), (0.565, 0.80)):
            parts.append(boxc("bar", (rr * math.cos(a), rr * math.sin(a), (z0 + z1) / 2), (0.006, 0.026, z1 - z0),
                              paint, bev=0.0025, seg=2, rot=(0, 0, a)))
    parts.append(lathe2("liner", [(0.0, 0.30), (0.205, 0.30), (0.205, 0.835), (0.199, 0.835), (0.199, 0.32), (0.0, 0.32)],
                        liner_m, verts=40))
    shell_o = [(0.245, 0.84), (0.245, 0.866), (0.236, 0.90), (0.205, 0.938), (0.15, 0.965), (0.08, 0.979), (0.0, 0.982)]
    shell_i = [(0.0, 0.974), (0.078, 0.971), (0.146, 0.958), (0.199, 0.932), (0.229, 0.897), (0.237, 0.866), (0.237, 0.84)]
    hood = lathe2("hood", shell_o + shell_i, paint, verts=48, closed=True, caps=False, sm=35)
    sub_box(hood, (0, -0.22, 0.905), (0.30, 0.2, 0.062))
    bevel(hood, 0.002, 2, angle=40)
    parts.append(hood)
    # opening frame lip (stainless) and the ash tray on top
    parts.append(lathe2("tray_top", [(0.0, 0.978), (0.074, 0.978), (0.078, 0.986), (0.075, 0.991), (0.069, 0.986),
                                     (0.0, 0.984)], ss, verts=32))
    for k in range(5):
        x = -0.04 + k * 0.02
        parts.append(box("slot", x - 0.004, x + 0.004, -0.045, 0.045, 0.9845, 0.9875, liner_m, 0.001))
    return fin("bin", parts, notes="round slotted steel litter bin (dark green paint) on a post + foot plate, galvanised "
               "liner, rain hood with front opening, stainless ash tray.")


def ground_axis(ob):
    """keep x / y (the model is built with its pole / post axis at x = y = 0), z min -> 0"""
    mn, mx = bounds(ob)
    ob.data.transform(Matrix.Translation(Vector((0, 0, -mn.z))))
    return ob


def taper_box(name, c, s0, s1, h, m, bev=0.01, seg=3):
    """box with bottom size s0=(x, y) and top size s1=(x, y), height h, bottom centre c"""
    bm = bmesh.new()
    vs = []
    for (sx, sy), z in ((s0, 0.0), (s1, h)):
        for (a, b) in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            vs.append(bm.verts.new((c[0] + a * sx / 2, c[1] + b * sy / 2, c[2] + z)))
    bm.faces.new(vs[0:4][::-1]); bm.faces.new(vs[4:8])
    for i in range(4):
        j = (i + 1) % 4
        bm.faces.new((vs[i], vs[j], vs[4 + j], vs[4 + i]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    ob = PL._obj(name, bm, m)
    return bevel(ob, bev, seg, angle=30)


def ball(name, c, r, m, verts=16):
    prof = [(r * math.sin(PI * k / 8), -r * math.cos(PI * k / 8)) for k in range(9)]
    prof[0] = (0.0, -r); prof[-1] = (0.0, r)
    ob = lathe2(name, prof, m, verts=verts, sm=60)
    ob.location = c
    return ob


def p_lamp_post():
    R()
    iron, glass = m_iron(), m_lantern_glass()
    parts = []
    def flutes(r, z, a):
        if 0.17 < z < 0.86:
            return r * (1.0 - 0.075 * (0.5 + 0.5 * math.cos(16 * a)) ** 3)
        return r
    prof = [(0.0, 0.0), (0.19, 0.0), (0.19, 0.035), (0.183, 0.045), (0.176, 0.05), (0.176, 0.07), (0.165, 0.082),
            (0.152, 0.092), (0.150, 0.104), (0.156, 0.116), (0.150, 0.128), (0.138, 0.14), (0.134, 0.17), (0.130, 0.22),
            (0.124, 0.40), (0.117, 0.60), (0.110, 0.80), (0.107, 0.855), (0.112, 0.875), (0.125, 0.89), (0.125, 0.925),
            (0.113, 0.94), (0.10, 0.95), (0.086, 0.975), (0.076, 1.02), (0.071, 1.10), (0.064, 2.0), (0.057, 3.08),
            (0.065, 3.10), (0.065, 3.14), (0.056, 3.16), (0.054, 3.30), (0.066, 3.32), (0.075, 3.345), (0.075, 3.38),
            (0.062, 3.41), (0.050, 3.45), (0.048, 3.50), (0.06, 3.52), (0.08, 3.545), (0.08, 3.56), (0.0, 3.56)]
    post = lathe2("post", prof, iron, verts=96, rfun=flutes, sm=35)
    parts.append(post)
    # ladder bar with ball ends
    parts.append(cyl("ladder", (-0.17, 0, 3.225), (0.17, 0, 3.225), 0.011, iron, verts=12))
    for sx in (-1, 1):
        parts.append(ball("lball", (sx * 0.178, 0, 3.225), 0.021, iron))
    # decorative scroll brackets under the lantern seat (4)
    for k in range(4):
        a = k * PI / 2 + PI / 4
        pts = catmull([(0.05, 3.40), (0.075, 3.44), (0.095, 3.52), (0.10, 3.555)], 5)
        rb = ribbon("brk", [(p[0], p[1]) for p in pts], 0.014, -0.006, 0.006, iron, 0.002)
        rb.rotation_euler = (0, 0, a + PI / 2)
        parts.append(rb)
    # lantern: base cup, glass, corner bars, frames, roof, finial
    parts.append(lathe2("cup", [(0.0, 3.555), (sq(0.06), 3.555), (sq(0.10), 3.60), (sq(0.106), 3.615), (sq(0.106), 3.64),
                                (0.0, 3.64)], iron, verts=4, rot=PI / 4, sm=0, bev=0.004))
    parts.append(lathe2("glass", [(0.0, 3.64), (sq(0.096), 3.64), (sq(0.158), 3.955), (0.0, 3.955)], glass, verts=4,
                        rot=PI / 4, sm=0))
    for (sx, sy) in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
        parts.append(cyl("cbar", (sx * 0.099, sy * 0.099, 3.635), (sx * 0.162, sy * 0.162, 3.96), 0.009, iron, verts=8))
    parts.append(lathe2("fbot", [(sq(0.09), 3.632), (sq(0.108), 3.632), (sq(0.108), 3.652), (sq(0.09), 3.652)], iron,
                        verts=4, rot=PI / 4, closed=True, caps=False, sm=0, bev=0.002))
    parts.append(lathe2("ftop", [(sq(0.150), 3.948), (sq(0.170), 3.948), (sq(0.170), 3.975), (sq(0.150), 3.975)], iron,
                        verts=4, rot=PI / 4, closed=True, caps=False, sm=0, bev=0.002))
    parts.append(lathe2("roof", [(0.0, 3.972), (sq(0.150), 3.972), (sq(0.19), 3.985), (sq(0.19), 4.0), (sq(0.178), 4.012),
                                 (sq(0.12), 4.06), (sq(0.065), 4.10), (sq(0.05), 4.108), (0.0, 4.108)], iron, verts=4,
                        rot=PI / 4, sm=0, bev=0.004))
    parts.append(lathe2("vent", [(0.0, 4.10), (0.052, 4.10), (0.052, 4.118), (0.062, 4.124), (0.062, 4.134), (0.045, 4.146),
                                 (0.024, 4.158), (0.016, 4.165), (0.0, 4.165)], iron, verts=24))
    parts.append(ball("fin", (0, 0, 4.178), 0.016, iron))
    parts.append(cyl("spike", (0, 0, 4.19), (0, 0, 4.2), 0.006, iron, r1=0.0005, verts=8))
    return fin("lamp_post", parts, notes="cast-iron old-town lamp post: fluted base, collar rings, tapered shaft, ladder "
               "bar, square tapered lantern (Light_ glass, emissive) with roof + finial. Lantern centre z ~3.8 m.")


def p_barrier_bikerack():
    R()
    g = m_galv()
    parts = []
    X = 1.2
    parts.append(bent_tube("frame", [(-X, 0, 0.035), (-X, 0, 1.081), (X, 0, 1.081), (X, 0, 0.035)], 0.019, g, bend=0.07,
                           verts=14))
    parts.append(cyl("rail", (-X, 0, 0.20), (X, 0, 0.20), 0.016, g, verts=14))
    n = 19
    for i in range(n):
        x = -1.08 + 2.16 * i / (n - 1)
        parts.append(cyl("bar", (x, 0, 0.20), (x, 0, 1.075), 0.008, g, verts=10))
    foot = [(-0.30, 0.004), (-0.24, 0.004), (-0.12, 0.030), (0.12, 0.030), (0.24, 0.004), (0.30, 0.004)]
    for sx in (-1, 1):
        parts.append(ribbon("foot", catmull(foot, 4), 0.008, sx * X - 0.025, sx * X + 0.025, g, 0.002))
        parts.append(box("cleat", sx * X - 0.026, sx * X + 0.026, -0.03, 0.03, 0.03, 0.075, g, 0.004))
        parts.append(box("pad", sx * X - 0.025, sx * X + 0.025, -0.30, -0.24, 0.0, 0.004, g, 0.001))
        parts.append(box("pad", sx * X - 0.025, sx * X + 0.025, 0.24, 0.30, 0.0, 0.004, g, 0.001))
    # coupling: hooks on +x, rings on -x
    for z in (0.30, 0.95):
        parts.append(bent_tube("hook", [(X + 0.012, 0, z), (X + 0.062, 0, z), (X + 0.062, 0, z - 0.05)], 0.0075, g,
                               bend=0.02, verts=8))
        parts.append(torus("ring", 0.022, 0.006, g, c=(-X - 0.034, 0, z), verts=16, minor=6))
    return fin("barrier_bikerack", parts, notes="galvanised crowd-control barrier (bike rack), 2.4 m frame + "
               "coupling hooks (+x) / rings (-x), flat feet. Chain them 2.45 m apart along x.")


def p_stanchion():
    R()
    ch = m_chrome()
    rub = mat("Rubber_Pad", (0.03, 0.03, 0.03), 0.85, 0.0)
    parts = []
    parts.append(lathe2("pad", [(0.0, 0.0), (0.162, 0.0), (0.162, 0.005), (0.0, 0.005)], rub, verts=48))
    parts.append(lathe2("base", [(0.0, 0.005), (0.168, 0.005), (0.172, 0.009), (0.173, 0.016), (0.168, 0.026),
                                 (0.150, 0.038), (0.120, 0.050), (0.085, 0.058), (0.050, 0.064), (0.036, 0.068),
                                 (0.036, 0.085), (0.030, 0.092), (0.0, 0.092)], ch, verts=48))
    parts.append(lathe2("post", [(0.0, 0.09), (0.0254, 0.09), (0.0254, 0.925), (0.0, 0.925)], ch, verts=32))
    parts.append(lathe2("top", [(0.0, 0.92), (0.031, 0.92), (0.034, 0.926), (0.034, 0.952), (0.030, 0.958), (0.024, 0.962),
                                (0.0, 0.962)], ch, verts=32))
    parts.append(ball("knob", (0, 0, 0.975), 0.025, ch, verts=24))
    for sx in (-1, 1):
        parts.append(torus("eye", 0.014, 0.0035, ch, c=(sx * 0.047, 0, 0.94), rot=(PI / 2, 0, 0), verts=16, minor=6))
        parts.append(cyl("eyestem", (sx * 0.032, 0, 0.94), (sx * 0.036, 0, 0.94), 0.005, ch, verts=8))
    return fin("stanchion", parts, tri_budget=15000, notes="polished steel rope-line stanchion: domed weighted base on "
               "a rubber pad, 51 mm post, ball top, rope eye rings on +-x at z 0.94 m. No rope (separate).")


def p_flagpole():
    R()
    alu = mat("Alumin_FlagPole", (0.82, 0.82, 0.84), 0.28, 1.0)
    gold = mat("Steel_GiltFinial", (0.85, 0.62, 0.25), 0.22, 1.0)
    rope = mat("Fabric_Halyard", (0.85, 0.85, 0.82), 0.8, 0.0)
    fa = mat("Fabric_FlagBurgundy", (0.30, 0.03, 0.07), 0.85, 0.0)
    fb = mat("Fabric_FlagSky", (0.45, 0.62, 0.78), 0.85, 0.0)
    parts = []
    parts.append(lathe2("collar", [(0.0, 0.0), (0.095, 0.0), (0.095, 0.018), (0.086, 0.03), (0.072, 0.12), (0.066, 0.15),
                                   (0.0, 0.15)], alu, verts=32))
    parts.append(lathe2("pole", [(0.0, 0.1), (0.0625, 0.1), (0.035, 7.86), (0.0, 7.86)], alu, verts=24))
    parts.append(lathe2("truck", [(0.0, 7.855), (0.042, 7.855), (0.042, 7.905), (0.030, 7.915), (0.0, 7.915)], alu, verts=24))
    parts.append(cyl("spindle", (0, 0, 7.91), (0, 0, 7.94), 0.008, gold, verts=10))
    parts.append(ball("finial", (0, 0, 7.958), 0.042, gold, verts=24))
    # cleat on the +x side at 1.25 m
    parts.append(box("cleat", 0.058, 0.072, -0.008, 0.008, 1.20, 1.32, alu, 0.003))
    parts.append(box("horn", 0.068, 0.082, -0.01, 0.01, 1.23, 1.29, alu, 0.004))
    # halyard (two runs) from the truck to the cleat
    for dy in (-0.006, 0.006):
        parts.append(cyl("hal", (0.044, dy, 7.88), (0.074, dy, 1.30), 0.0028, rope, verts=6))
    # limp flag hanging from the halyard (calm day keeps the bounds near the pole); bicolour split across the folds
    nu, nv = 36, 24
    bm = bmesh.new()
    uvl = bm.loops.layers.uv.verify()
    V = []
    for j in range(nu + 1):
        u = j / nu
        row = []
        for i in range(nv + 1):
            v = i / nv
            ztop = 7.83 - 0.12 * v ** 1.5
            zbot = 6.83 - 0.85 * v ** 0.8
            z = ztop + (zbot - ztop) * u
            hal_x = 0.044 + (0.074 - 0.044) * (7.88 - z) / (7.88 - 1.30)
            x = hal_x + 0.006 + 0.07 * v * (1 - 0.3 * u) + 0.012 * math.sin(3 * PI * v) * v
            y = (0.085 * math.sin(3.1 * PI * v + 0.6 * u) * (0.3 + 0.7 * v)
                 + 0.014 * math.sin(7 * u + 2 * v) * v)
            row.append(bm.verts.new((x, y, z)))
        V.append(row)
    for j in range(nu):
        for i in range(nv):
            f = bm.faces.new((V[j][i], V[j][i + 1], V[j + 1][i + 1], V[j + 1][i]))
            f.material_index = 0 if (i + 0.5) / nv < 0.5 else 1
            for l, (a, b) in zip(f.loops, ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1))):
                l[uvl].uv = (a / nv, 1 - b / nu)
    flag = PL._obj("flag", bm, None)
    flag.data.materials.append(fa); flag.data.materials.append(fb)
    so = flag.modifiers.new("solid", "SOLIDIFY"); so.thickness = 0.004; so.offset = 0
    smooth(flag, 80)
    parts.append(flag)
    for z in (7.83, 6.85):
        parts.append(cyl("clip", (0.046 + (0.074 - 0.044) * (7.88 - z) / 6.58, 0, z - 0.02),
                         (0.046 + (0.074 - 0.044) * (7.88 - z) / 6.58, 0, z + 0.02), 0.006, alu, verts=8))
    pivot_patch(ground_axis)
    return fin("flagpole", parts, notes="8 m tapered aluminium flagpole, gilt ball finial, halyard to a cleat on +x, "
               "fictional plain burgundy / sky-blue bicolour flag hanging limp (calm) on the +x side. PIVOT = pole axis "
               "(not the bounds centre).")


def p_lamp_led():
    R()
    pole_m = mat("Steel_PolePaint", (0.42, 0.43, 0.44), 0.42, 0.55)
    head_m = mat("Alumin_LEDHead", (0.09, 0.095, 0.10), 0.45, 0.4)
    lens = mat("Light_LEDLens", (0.92, 0.95, 1.0), 0.15, 0.0, emission=(0.95, 0.97, 1.0), emit_strength=4.0)
    parts = []
    parts.append(lathe2("shroud", [(0.0, 0.0), (0.14, 0.0), (0.14, 0.02), (0.128, 0.04), (0.105, 0.30), (0.092, 0.36),
                                   (0.087, 0.375), (0.0, 0.375)], pole_m, verts=32))
    parts.append(lathe2("pole", [(0.0, 0.3), (0.085, 0.3), (0.046, 7.62), (0.050, 7.63), (0.050, 7.66), (0.036, 7.68),
                                 (0.0, 7.685)], pole_m, verts=28))
    # service door on the street side
    parts.append(boxc("door", (0, -0.082, 0.95), (0.09, 0.014, 0.34), pole_m, bev=0.005))
    parts.append(cyl("lock", (0, -0.088, 0.86), (0, -0.094, 0.86), 0.008, head_m, verts=8))
    # arm: rises out of the pole top and sweeps to -y, slight upward tilt
    arm_pts = [(0, 0, 7.42), (0, 0, 7.70), (0, -0.07, 7.83), (0, -0.25, 7.89), (0, -0.62, 7.915)]
    parts.append(tube("arm", catmull(arm_pts, 6), 0.032, pole_m, verts=14))
    parts.append(lathe2("armcollar", [(0.0, 7.40), (0.055, 7.40), (0.055, 7.46), (0.0, 7.46)], pole_m, verts=24, bev=0.004))
    # LED head (tilted 5 deg up toward the street)
    head = taper_box("head", (0, 0, 0), (0.30, 0.50), (0.27, 0.44), 0.075, head_m, bev=0.018, seg=3)
    fins = []
    for k in range(7):
        x = -0.09 + k * 0.03
        fins.append(box("fin", x - 0.003, x + 0.003, -0.17, 0.17, 0.07, 0.092, head_m, 0.002))
    lensp = box("lens", -0.105, 0.105, -0.19, 0.19, -0.004, 0.003, lens, 0.002)
    spig = cyl("spig", (0, 0.24, 0.04), (0, 0.32, 0.04), 0.036, head_m, verts=14)
    for o in [head, lensp, spig] + fins:
        o.matrix_world = Matrix.Translation((0, -0.86, 7.875)) @ Matrix.Rotation(math.radians(-5), 4, "X") @ o.matrix_world
        parts.append(o)
    pivot_patch(ground_axis)
    return fin("lamp_led", parts, notes="slim tapered steel LED street pole (8 m) with a swept arm and a flat LED "
               "head (Light_ lens on the underside) reaching ~1.1 m toward -y. PIVOT = pole axis (x = y = 0), "
               "head toward -y (street).")


def p_lantern_wall():
    R()
    iron, glass = m_iron(), m_lantern_glass()
    parts = []
    # wall plate (back face at y = 0) with rounded ends + 4 fixings
    plate = [(0.0, 0.0), (0.0, 0.42)]
    parts.append(boxc("plate", (0, -0.012, 0.21), (0.15, 0.024, 0.42), iron, bev=0.008, seg=3))
    parts.append(boxc("plate2", (0, -0.028, 0.21), (0.11, 0.012, 0.36), iron, bev=0.005, seg=2))
    for (x, z) in ((-0.05, 0.04), (0.05, 0.04), (-0.05, 0.38), (0.05, 0.38)):
        parts.append(cyl("fix", (x, -0.024, z), (x, -0.032, z), 0.01, iron, r1=0.007, verts=10))
    # arm (two parallel bars joined by scrolls) toward -y; lantern sits on the arm end
    arm_top = catmull([(-0.03, 0.30), (-0.20, 0.305), (-0.38, 0.31), (-0.48, 0.31)], 6)
    for x in (-0.028, 0.028):
        parts.append(ribbon("arm", arm_top, 0.026, x - 0.009, x + 0.009, iron, 0.003))
    # under-strut scroll from the plate bottom to the arm
    strut = catmull([(-0.03, 0.06), (-0.10, 0.10), (-0.20, 0.19), (-0.30, 0.27), (-0.36, 0.297)], 6)
    parts.append(ribbon("strut", strut, 0.022, -0.009, 0.009, iron, 0.003))
    c = Vector((-0.17, 0.215))
    sp = []
    for k in range(40):
        t = k / 39
        a = 0.2 + t * 1.6 * TAU
        r = 0.055 * (1 - 0.75 * t)
        sp.append((c.x + r * math.cos(a), c.y + r * math.sin(a)))
    parts.append(ribbon("scroll", sp, 0.014, -0.008, 0.008, iron, 0.002, w1=0.01))
    c2 = Vector((-0.06, 0.20))
    sp2 = []
    for k in range(30):
        t = k / 29
        a = PI + 0.3 - t * 1.4 * TAU
        r = 0.04 * (1 - 0.7 * t)
        sp2.append((c2.x + r * math.cos(a), c2.y + r * math.sin(a)))
    parts.append(ribbon("scroll2", sp2, 0.012, -0.007, 0.007, iron, 0.002, w1=0.009))
    # lantern on the arm end (centre y = -0.49)
    L = Matrix.Translation((0, -0.49, 0.322))
    lp = []
    lp.append(lathe2("seat", [(0.0, 0.0), (0.05, 0.0), (0.05, 0.02), (0.0, 0.02)], iron, verts=20))
    lp.append(lathe2("cup", [(0.0, 0.015), (sq(0.05), 0.015), (sq(0.095), 0.05), (sq(0.10), 0.065), (sq(0.10), 0.08),
                             (0.0, 0.08)], iron, verts=4, rot=PI / 4, sm=0, bev=0.004))
    lp.append(lathe2("glass", [(0.0, 0.08), (sq(0.09), 0.08), (sq(0.145), 0.38), (0.0, 0.38)], glass, verts=4,
                     rot=PI / 4, sm=0))
    for (sx, sy) in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
        lp.append(cyl("cbar", (sx * 0.093, sy * 0.093, 0.075), (sx * 0.149, sy * 0.149, 0.385), 0.008, iron, verts=8))
    lp.append(lathe2("fbot", [(sq(0.085), 0.072), (sq(0.101), 0.072), (sq(0.101), 0.09), (sq(0.085), 0.09)], iron,
                     verts=4, rot=PI / 4, closed=True, caps=False, sm=0, bev=0.002))
    lp.append(lathe2("ftop", [(sq(0.138), 0.374), (sq(0.156), 0.374), (sq(0.156), 0.398), (sq(0.138), 0.398)], iron,
                     verts=4, rot=PI / 4, closed=True, caps=False, sm=0, bev=0.002))
    lp.append(lathe2("roof", [(0.0, 0.395), (sq(0.14), 0.395), (sq(0.178), 0.405), (sq(0.178), 0.418), (sq(0.165), 0.43),
                              (sq(0.10), 0.475), (sq(0.05), 0.505), (sq(0.04), 0.51), (0.0, 0.51)], iron, verts=4,
                     rot=PI / 4, sm=0, bev=0.004))
    lp.append(lathe2("vent", [(0.0, 0.505), (0.04, 0.505), (0.04, 0.52), (0.048, 0.526), (0.048, 0.534), (0.03, 0.546),
                              (0.014, 0.556), (0.0, 0.556)], iron, verts=20))
    lp.append(ball("fin", (0, 0, 0.567), 0.012, iron))
    lp.append(cyl("spike", (0, 0, 0.576), (0, 0, 0.578), 0.004, iron, r1=0.0005, verts=8))
    for o in lp:
        o.matrix_world = L @ o.matrix_world
        parts.append(o)
    pivot_patch(ground_wall)
    return fin("lantern_wall", parts, tri_budget=15000, notes="cast-iron wall-bracket lantern: wall plate + scroll "
               "bracket, square lantern (Light_ glass) on the arm end. PIVOT = wall plate bottom centre, wall plane "
               "(plate back face) at y = 0, arm toward -y (lantern centre y = -0.49, z ~0.55).")


def rrect(w, h, r, n=6, cx=0.0, cz=0.0):
    """rounded rectangle outline [(x, z)] counter-clockwise, corner radius r, n segments per corner"""
    pts = []
    for (sx, sz, a0) in ((1, 1, 0.0), (-1, 1, PI / 2), (-1, -1, PI), (1, -1, 1.5 * PI)):
        ccx, ccz = cx + sx * (w / 2 - r), cz + sz * (h / 2 - r)
        for k in range(n + 1):
            a = a0 + (PI / 2) * k / n
            pts.append((ccx + r * math.cos(a), ccz + r * math.sin(a)))
    return pts


def frame_ring(name, outer, inner, y0, y1, m, bev=0.0):
    """closed ring between two outlines [(x, z)] of equal length, extruded along y from y0 to y1"""
    bm = bmesh.new()
    n = len(outer)
    o0 = [bm.verts.new((x, y0, z)) for x, z in outer]; o1 = [bm.verts.new((x, y1, z)) for x, z in outer]
    i0 = [bm.verts.new((x, y0, z)) for x, z in inner]; i1 = [bm.verts.new((x, y1, z)) for x, z in inner]
    for k in range(n):
        j = (k + 1) % n
        bm.faces.new((o0[k], o0[j], i0[j], i0[k]))
        bm.faces.new((o1[k], i1[k], i1[j], o1[j]))
        bm.faces.new((o0[k], o1[k], o1[j], o0[j]))
        bm.faces.new((i0[k], i0[j], i1[j], i1[k]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    ob = PL._obj(name, bm, m)
    smooth(ob, 40)
    return bevel(ob, bev, 2, angle=40) if bev > 0 else ob


def p_planter():
    R()
    g = m_granite()
    soil = mat("Stone_Soil", (0.12, 0.08, 0.05), 0.95, 0.0, tex="forest_ground_06", uv_scale=1.0)
    parts = []
    parts.append(taper_box("plinth", (0, 0, 0), (1.17, 1.17), (1.15, 1.15), 0.075, g, bev=0.012, seg=3))
    parts.append(taper_box("body", (0, 0, 0.07), (1.12, 1.12), (1.11, 1.11), 0.58, g, bev=0.01, seg=3))
    # coping: 4 stones with joints (front/back full length, sides between)
    cw, z0, z1 = 0.14, 0.645, 0.75
    parts.append(box("cop_f", -0.6, 0.6, -0.6, -0.6 + cw, z0, z1, g, 0.014, 3))
    parts.append(box("cop_b", -0.6, 0.6, 0.6 - cw, 0.6, z0, z1, g, 0.014, 3))
    parts.append(box("cop_l", -0.6, -0.6 + cw, -0.6 + cw + 0.003, 0.6 - cw - 0.003, z0, z1, g, 0.014, 3))
    parts.append(box("cop_r", 0.6 - cw, 0.6, -0.6 + cw + 0.003, 0.6 - cw - 0.003, z0, z1, g, 0.014, 3))
    # soil: a slightly mounded surface inside the coping
    n = 16
    bm = bmesh.new()
    a = 0.6 - cw + 0.002
    V = [[bm.verts.new((-a + 2 * a * i / n, -a + 2 * a * j / n, 0.0)) for i in range(n + 1)] for j in range(n + 1)]
    for j in range(n + 1):
        for i in range(n + 1):
            u, v = i / n * 2 - 1, j / n * 2 - 1
            e = max(abs(u), abs(v))
            V[j][i].co.z = 0.69 + 0.035 * (1 - e ** 3) + 0.008 * math.sin(7.1 * u + 3.3 * v) * math.cos(5.3 * v - 1.7 * u)
    for j in range(n):
        for i in range(n):
            bm.faces.new((V[j][i], V[j][i + 1], V[j + 1][i + 1], V[j + 1][i]))
    # close the soil block (sides down into the planter)
    edge = [V[0][i] for i in range(n + 1)] + [V[j][n] for j in range(1, n + 1)] + \
           [V[n][i] for i in range(n - 1, -1, -1)] + [V[j][0] for j in range(n - 1, 0, -1)]
    low = [bm.verts.new((v.co.x, v.co.y, 0.62)) for v in edge]
    for k in range(len(edge)):
        j = (k + 1) % len(edge)
        bm.faces.new((edge[k], low[k], low[j], edge[j]))
    bm.faces.new(low)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    so = PL._obj("soil", bm, soil)
    smooth(so, 60)
    parts.append(so)
    # drainage weep slot at the foot of the front face
    parts.append(box("weep", -0.04, 0.04, -0.562, -0.55, 0.075, 0.095, soil, 0.002))
    return fin("planter", parts, notes="granite planter box: plinth, body, 4-piece coping with joints, mounded soil "
               "top (no plants; add foliage in UE if wanted, soil surface z ~0.69-0.73).")


def p_flagpole_wall():
    R()
    pole_m = mat("Alumin_PoleWhite", (0.86, 0.86, 0.84), 0.35, 0.3)
    brk = m_anthracite()
    gold = mat("Steel_GiltFinial", (0.85, 0.62, 0.25), 0.22, 1.0)
    fa = mat("Fabric_FlagBurgundy", (0.30, 0.03, 0.07), 0.85, 0.0)
    fb = mat("Fabric_FlagSky", (0.45, 0.62, 0.78), 0.85, 0.0)
    parts = []
    d = Vector((0, -math.cos(PI / 4), math.sin(PI / 4)))
    # wall / rail bracket: back plate (back face y = 0), 45 deg socket with gusset
    parts.append(box("plate", -0.05, 0.05, -0.012, 0.0, 0.0, 0.22, brk, 0.004))
    for (x, z) in ((0.0, 0.025), (0.0, 0.195)):
        parts.append(cyl("screw", (x, -0.012, z), (x, -0.018, z), 0.008, brk, r1=0.005, verts=8))
    s0 = Vector((0, -0.03, 0.085))
    parts.append(cyl("socket", s0 - d * 0.03, s0 + d * 0.17, 0.026, brk, verts=20, bev=0.003))
    parts.append(ribbon("gusset", [(-0.012, 0.03), (-0.07, 0.07), (-0.11, 0.115)], 0.03, -0.005, 0.005, brk, 0.002))
    parts.append(cyl("thumb", s0 + d * 0.12 + Vector((0.026, 0, 0)), s0 + d * 0.12 + Vector((0.05, 0, 0)), 0.006, brk,
                     verts=8))
    L = 2.3
    p0 = s0 + d * 0.02
    parts.append(cyl("pole", p0, p0 + d * L, 0.0175, pole_m, r1=0.015, verts=16))
    parts.append(ball("fin", tuple(p0 + d * (L + 0.03)), 0.03, gold, verts=16))
    parts.append(cyl("finstem", p0 + d * (L - 0.005), p0 + d * (L + 0.01), 0.008, gold, verts=8))
    # flag: hoist along the pole (sleeve), cloth hangs vertically below it, gentle folds; bicolour split by drop
    s_a, s_b, D = 1.08, 2.23, 0.72
    nu, nv = 28, 16
    bm = bmesh.new()
    uvl = bm.loops.layers.uv.verify()
    V = []
    for j in range(nv + 1):
        v = j / nv
        row = []
        for i in range(nu + 1):
            u = i / nu
            q = p0 + d * (s_a + (s_b - s_a) * u)
            sag = 0.05 * v * (1 - u) + 0.02 * math.sin(PI * u) * v
            x = 0.036 * math.sin(3 * PI * u + 1.3 * v) * v + 0.008 * math.sin(9 * u) * v
            row.append(bm.verts.new((x, q.y - 0.018 * v + 0.02 * v * u, q.z - 0.02 - D * v - sag)))
        V.append(row)
    for j in range(nv):
        for i in range(nu):
            f = bm.faces.new((V[j][i], V[j][i + 1], V[j + 1][i + 1], V[j + 1][i]))
            f.material_index = 0 if (j + 0.5) / nv < 0.5 else 1
            for l, (a, b) in zip(f.loops, ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1))):
                l[uvl].uv = (a / nu, 1 - b / nv)
    flag = PL._obj("flag", bm, None)
    flag.data.materials.append(fa); flag.data.materials.append(fb)
    so = flag.modifiers.new("solid", "SOLIDIFY"); so.thickness = 0.004; so.offset = 0
    smooth(flag, 80)
    parts.append(flag)
    # sleeve along the pole + 2 clips
    parts.append(cyl("sleeve", p0 + d * (s_a - 0.005), p0 + d * (s_b + 0.005), 0.021, fa, verts=14))
    pivot_patch(ground_wall)
    return fin("flagpole_wall", parts, tri_budget=15000, notes="wall / balcony-rail flag holder: anthracite bracket "
               "with a 45 deg socket, 2.3 m white aluminium pole pointing toward -y and up, gilt ball, fictional "
               "burgundy / sky-blue bicolour flag hanging from a sleeve. PIVOT = bracket plate bottom centre, mounting "
               "plane (plate back face) at y = 0. Bounds ~0.1 x 1.7 x 1.8 m: the catalogue box [0.12, 1.8, 0.12] "
               "cannot hold a 45 deg pole (y matches, z is the pole rise).")


def p_sign_blank():
    R()
    g = m_galv()
    face = mat("Alumin_SignFace", (0.86, 0.87, 0.86), 0.38, 0.0)
    back = mat("Alumin_SignBack", (0.62, 0.63, 0.64), 0.48, 0.9)
    cap = mat("Plastic_PostCap", (0.03, 0.03, 0.03), 0.5, 0.0)
    parts = []
    parts.append(cyl("post", (0, 0, 0), (0, 0, 2.555), 0.030, g, verts=20))
    parts.append(lathe2("cap", [(0.0, 2.55), (0.0325, 2.55), (0.0325, 2.565), (0.028, 2.578), (0.015, 2.584),
                                (0.0, 2.586)], cap, verts=20))
    W, H, zc = 0.70, 0.62, 2.285
    yf = -0.052
    parts.append(boxc("sheet", (0, yf + 0.0015, zc), (W, 0.003, H), back, bev=0.0012, seg=2))
    parts.append(boxc("film", (0, yf - 0.0003, zc), (W - 0.012, 0.0012, H - 0.012), face, bev=0.0004, seg=1))
    # folded rim (25 mm) toward the back
    rd = 0.02
    for (cx, cz, sx, sz) in ((0, zc + H / 2 - 0.0015, W, 0.003), (0, zc - H / 2 + 0.0015, W, 0.003),
                             (-W / 2 + 0.0015, zc, 0.003, H), (W / 2 - 0.0015, zc, 0.003, H)):
        parts.append(boxc("rim", (cx, yf + 0.003 + rd / 2, cz), (sx, rd, sz), back, bev=0.001, seg=1))
    # back channels + clamps around the post
    for z in (zc - 0.17, zc + 0.17):
        parts.append(boxc("chan", (0, -0.040, z), (W - 0.04, 0.014, 0.04), back, bev=0.003))
        parts.append(boxc("clampblk", (0, -0.0305, z), (0.09, 0.008, 0.04), g, bev=0.002))
        arc = [(0.034 * math.cos(a), -0.028 + 0.034 * math.sin(a) + 0.028, z) for a in
               [-0.1 + (PI + 0.2) * k / 16 for k in range(17)]]
        parts.append(tube("ubolt", [(-0.04, -0.03, z)] + [(x, y, zz) for (x, y, zz) in arc][::-1][1:-1] +
                          [(0.04, -0.03, z)], 0.0045, g, verts=8))
        for sx in (-1, 1):
            parts.append(cyl("nut", (sx * 0.04, -0.034, z), (sx * 0.04, -0.042, z), 0.008, g, verts=6))
    return fin("sign_blank", parts, notes="galvanised 60 mm sign post, black cap, blank 0.70 x 0.62 m aluminium plate "
               "(front: plain light grey retro film, Alumin_SignFace; back: raw aluminium with folded rim + 2 "
               "channels), U-bolt clamps. Plate front faces -y; post axis ~ at the pivot.")


def p_street_plate():
    R()
    blue = mat("Ceramic_EnamelBlue", (0.03, 0.10, 0.36), 0.18, 0.0)
    white = mat("Ceramic_EnamelWhite", (0.88, 0.88, 0.86), 0.2, 0.0)
    scr = m_stainless()
    parts = []
    W, H = 0.60, 0.25
    # plate body (rounded corners), rolled toward the wall: back at y = +0.015
    body = prism("body", rrect(W, H, 0.02, 6), -0.004, 0.012, blue, bev=0.003, seg=3)
    parts.append(body)
    parts.append(prism("roll", rrect(W - 0.01, H - 0.01, 0.017, 6), 0.012, 0.0185, blue, bev=0.0015, seg=1))
    # slightly domed field in front
    parts.append(prism("field", rrect(W - 0.05, H - 0.05, 0.012, 6), -0.0065, -0.003, blue, bev=0.002, seg=2))
    # raised white rim line
    o = rrect(W - 0.022, H - 0.022, 0.014, 6)
    i = rrect(W - 0.036, H - 0.036, 0.007, 6)
    parts.append(frame_ring("rim", o, i, -0.0075, -0.002, white, bev=0.0012))
    for sx in (-1, 1):
        p = Vector((sx * 0.285, -0.004, 0.0))
        parts.append(cyl("screw", p, p + Vector((0, -0.006, 0)), 0.006, scr, r1=0.004, verts=10))
    return fin("street_plate", parts, tri_budget=15000, notes="blank enamel street-name plate (blue field, raised "
               "white rim, 2 stainless screws), no text. Default bounds pivot: the back face (wall plane) is at "
               "y = +0.0145 from the pivot (bounds y -0.0145..+0.0145 incl. screws); x centred, z 0 = plate bottom.")


def p_utility_cabinet():
    R()
    paint = mat("Steel_CabinetPaint", (0.36, 0.38, 0.35), 0.5, 0.0, tex="green_metal_rust", tint=(1.45, 1.26, 1.72))
    dark = mat("Steel_VentDark", (0.03, 0.03, 0.03), 0.6, 0.3)
    hw = m_stainless()
    conc = mat("Concrete_Plinth", (0.4, 0.4, 0.38), 0.85, 0.0, tex="Concrete031", uv_scale=1.0)
    parts = []
    W, D = 0.88, 0.36
    parts.append(taper_box("plinth", (0, 0, 0), (0.86, 0.36), (0.85, 0.35), 0.12, conc, bev=0.012, seg=2))
    parts.append(box("body", -W / 2, W / 2, -D / 2, D / 2, 0.12, 1.24, paint, 0.006, 2))
    parts.append(taper_box("roof", (0, 0, 1.235), (0.90, 0.40), (0.885, 0.385), 0.045, paint, bev=0.008, seg=2))
    parts.append(box("drip", -0.45, 0.45, -0.2, 0.2, 1.232, 1.240, paint, 0.002, 1))
    yf = -D / 2
    dw, gap, z0, z1 = 0.426, 0.006, 0.145, 1.215
    for sx in (-1, 1):
        x0 = sx * gap / 2
        x1 = sx * (gap / 2 + dw)
        xa, xb = min(x0, x1), max(x0, x1)
        parts.append(box("door", xa, xb, yf - 0.005, yf + 0.001, z0, z1, paint, 0.003, 2))
        # stiffening press lines
        parts.append(box("press", xa + 0.04, xb - 0.04, yf - 0.007, yf - 0.004, z0 + 0.30, z1 - 0.30, paint, 0.002, 1))
        # louvres: bottom + top of each door
        for zc in (z0 + 0.12, z1 - 0.12):
            parts.append(box("vback", xa + 0.06, xb - 0.06, yf - 0.006, yf - 0.004, zc - 0.07, zc + 0.07, dark, 0.001, 1))
            for k in range(6):
                zz = zc - 0.055 + k * 0.022
                parts.append(boxc("louvre", ((xa + xb) / 2, yf - 0.009, zz), (xb - xa - 0.13, 0.004, 0.02), paint,
                                  bev=0.001, seg=1, rot=(math.radians(-40), 0, 0)))
            parts.append(box("vtop", xa + 0.055, xb - 0.055, yf - 0.011, yf - 0.004, zc + 0.07, zc + 0.078, paint,
                             0.001, 1))
            parts.append(box("vbot", xa + 0.055, xb - 0.055, yf - 0.011, yf - 0.004, zc - 0.078, zc - 0.07, paint, 0.001, 1))
        # hinges on the outer edge
        xh = sx * (W / 2 + 0.004)
        for zh in (0.28, 0.68, 1.08):
            parts.append(cyl("hinge", (xh, yf - 0.006, zh - 0.035), (xh, yf - 0.006, zh + 0.035), 0.008, paint, verts=10))
        # handle + lock near the meeting edge
        xl = sx * (gap / 2 + 0.045)
        parts.append(box("handle_base", xl - 0.016, xl + 0.016, yf - 0.012, yf - 0.004, 0.62, 0.74, hw, 0.003))
        parts.append(box("lever", xl - 0.009, xl + 0.009, yf - 0.03, yf - 0.012, 0.64, 0.72, hw, 0.004))
        parts.append(cyl("lock", (xl, yf - 0.012, 0.79), (xl, yf - 0.02, 0.79), 0.011, hw, verts=12))
    # side vents
    for sx in (-1, 1):
        xs = sx * (W / 2)
        parts.append(box("svback", xs - 0.003, xs + 0.003, -0.12, 0.12, 1.02, 1.14, dark, 0.001, 1))
        for k in range(5):
            zz = 1.035 + k * 0.022
            parts.append(boxc("slouv", (xs + sx * 0.005, 0, zz), (0.004, 0.23, 0.02), paint, bev=0.001, seg=1,
                              rot=(0, math.radians(40 * sx), 0)))
    # earthing stud + small blank ID plate on the left door
    parts.append(box("idplate", -0.30, -0.18, yf - 0.008, yf - 0.005, 1.05, 1.11, hw, 0.002))
    return fin("utility_cabinet", parts, notes="street utility cabinet: grey-green painted steel, two doors with "
               "hinges, lever handles + locks, louvred vents (doors + sides), rain roof, concrete plinth. Blank ID "
               "plate, no text.")


def p_drinking_fountain():
    R()
    g = m_granite()
    brass = m_brass()
    parts = []
    parts.append(taper_box("base", (0, 0, 0), (0.60, 0.60), (0.57, 0.57), 0.09, g, bev=0.012, seg=3))
    parts.append(taper_box("step", (0, 0, 0.088), (0.42, 0.42), (0.40, 0.40), 0.07, g, bev=0.01, seg=3))
    def flutes(r, z, a):
        if 0.30 < z < 0.74:
            return r * (1.0 - 0.06 * (0.5 + 0.5 * math.cos(12 * a)) ** 3)
        return r
    col = [(0.0, 0.155), (0.17, 0.155), (0.17, 0.18), (0.155, 0.195), (0.148, 0.215), (0.152, 0.23), (0.14, 0.245),
           (0.128, 0.26), (0.122, 0.29), (0.118, 0.31), (0.113, 0.50), (0.108, 0.72), (0.106, 0.745), (0.112, 0.755),
           (0.125, 0.765), (0.125, 0.78), (0.112, 0.79), (0.0, 0.79)]
    parts.append(lathe2("column", col, g, verts=72, rfun=flutes, sm=35))
    bowl = [(0.0, 0.785), (0.10, 0.785), (0.15, 0.81), (0.21, 0.86), (0.255, 0.91), (0.282, 0.95), (0.29, 0.975),
            (0.286, 0.99), (0.276, 0.997), (0.258, 0.997), (0.248, 0.985), (0.22, 0.955), (0.16, 0.935), (0.08, 0.925),
            (0.0, 0.922)]
    parts.append(lathe2("bowl", bowl, g, verts=64, sm=40))
    parts.append(lathe2("drain", [(0.0, 0.922), (0.032, 0.922), (0.034, 0.926), (0.0, 0.926)], brass, verts=16))
    # bubbler pillar at the back with a gooseneck spout + push button
    yb = 0.15
    parts.append(lathe2("bub", [(0.0, 0.92), (0.034, 0.92), (0.03, 0.94), (0.024, 0.96), (0.022, 1.04), (0.026, 1.05),
                                (0.026, 1.06), (0.018, 1.07), (0.0, 1.072)], brass, verts=20))
    parts[-1].location = (0, yb, 0)
    parts.append(bent_tube("spout", [(0, yb, 1.06), (0, yb, 1.09), (0, 0.055, 1.09), (0, 0.045, 1.065)], 0.009, brass,
                           bend=0.025, verts=10))
    parts.append(cyl("nozzle", (0, 0.045, 1.07), (0, 0.043, 1.058), 0.0095, brass, r1=0.007, verts=10))
    parts.append(cyl("button", (0, yb - 0.022, 1.005), (0, yb - 0.034, 1.005), 0.015, brass, verts=14))
    return fin("drinking_fountain", parts, notes="granite drinking fountain: two-step base, fluted column, round "
               "basin with brass drain, brass bubbler + gooseneck spout + push button at the back (+y).")


PROPS = {
    "bench": p_bench, "bollard_granite": p_bollard_granite, "bollard_steel": p_bollard_steel, "bin": p_bin,
    "lamp_post": p_lamp_post, "barrier_bikerack": p_barrier_bikerack, "stanchion": p_stanchion, "flagpole": p_flagpole,
    "lamp_led": p_lamp_led, "lantern_wall": p_lantern_wall, "planter": p_planter, "flagpole_wall": p_flagpole_wall,
    "sign_blank": p_sign_blank, "street_plate": p_street_plate, "utility_cabinet": p_utility_cabinet,
    "drinking_fountain": p_drinking_fountain,
}

if __name__ == "__main__":
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    names = list(PROPS) if (not argv or argv == ["all"]) else argv
    for n in names:
        PROPS[n]()
