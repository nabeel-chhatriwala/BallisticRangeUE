# W14 KIT props, event / security layer: magnetometer, screening_table, press_riser, market_stall, event_tent,
# bus_shelter, ad_column, pa_tower, stage, cafe_set, parasol, memorial, floodlight_mast, fence_panel, gate_barrier.
#   blender -b --factory-startup -t 8 --python props_event.py -- <prop> [<prop> ...]   (or "all")
# All procedural (props_lib + local CC0 texture sets). Frame: metres, z up, length along +x, front (viewer) faces -y.
import sys, os, math, random
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from props_lib import *  # noqa
import bpy, bmesh
from mathutils import Vector, Matrix, Euler
import numpy as np

GEN = "/tmp/claude-1000/s/836036347022/scratchpad/props/event/gen"   # generated (procedural) texture images
LINEN = dict(normal_dx=TEX + "/rough_linen/rough_linen_nor_dx_2k.jpg", rough=TEX + "/rough_linen/rough_linen_Rough_2k.jpg")
AUTHOR = "procedural (Blender, props_event.py)"
R = math.radians


# ------------------------------------------------------------------------------------------------ local helpers
def ptube_bm(bm, pts, r, sides=6, caps=True):
    """low-poly round tube along a polyline into an existing bmesh (parallel-transport frames, mitred joints)"""
    P = [Vector(p) for p in pts]
    t0 = (P[1] - P[0]).normalized()
    ref = Vector((0, 0, 1)) if abs(t0.z) < 0.9 else Vector((1, 0, 0))
    n = t0.cross(ref).normalized()
    rings = []
    for i, p in enumerate(P):
        if i == 0:
            t = (P[1] - P[0]).normalized()
        elif i == len(P) - 1:
            t = (P[-1] - P[-2]).normalized()
        else:
            din, dout = (P[i] - P[i - 1]).normalized(), (P[i + 1] - P[i]).normalized()
            t = (din + dout).normalized()
        n = (n - t * n.dot(t)).normalized()
        b = t.cross(n)
        k = None; sc = 1.0
        if 0 < i < len(P) - 1:
            kk = dout - din
            if kk.length > 1e-6:
                k = kk.normalized(); sc = 1.0 / max(0.35, din.dot(t))
        ring = []
        for s in range(sides):
            a = 2 * math.pi * s / sides
            off = n * math.cos(a) * r + b * math.sin(a) * r
            if k is not None:
                off = off + k * off.dot(k) * (sc - 1)
            ring.append(bm.verts.new(p + off))
        rings.append(ring)
    for ra, rb in zip(rings, rings[1:]):
        for s in range(sides):
            f = bm.faces.new((ra[s], ra[(s + 1) % sides], rb[(s + 1) % sides], rb[s]))
            f.smooth = True
    if caps:
        bm.faces.new(list(reversed(rings[0])))
        bm.faces.new(rings[-1])


def ptube(name, pts, r, m, sides=8, caps=True):
    bm = bmesh.new()
    ptube_bm(bm, pts, r, sides, caps)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    ob = mk(name, bm, m)
    return ob


def mk(name, bm, m):
    me = bpy.data.meshes.new(name)
    bm.normal_update(); bm.to_mesh(me); bm.free()
    ob = link(bpy.data.objects.new(name, me))
    if m is not None:
        ob.data.materials.append(m)
    _sharp(ob, 50)
    return ob


def _sharp(ob, ang):
    """smooth shading with sharp edges above ang deg, without operators (fast for many objects)"""
    me = ob.data
    bm = bmesh.new(); bm.from_mesh(me)
    for f in bm.faces:
        f.smooth = True
    for e in bm.edges:
        if len(e.link_faces) == 2:
            if e.link_faces[0].normal.angle(e.link_faces[1].normal, 0) > math.radians(ang):
                e.smooth = False
        else:
            e.smooth = False
    bm.to_mesh(me); bm.free()


def beam(name, p0, p1, w, h, m, bev=0.003, seg=2, up=(0, 0, 1)):
    """rectangular member from p0 to p1 (w across, h along 'up')"""
    p0, p1 = Vector(p0), Vector(p1)
    d = p1 - p0; L = d.length
    ob = box(name, -L / 2, L / 2, -w / 2, w / 2, -h / 2, h / 2, m, bev, seg)
    x = d.normalized(); u = Vector(up)
    if abs(x.dot(u)) > 0.99:
        u = Vector((0, 1, 0)) if abs(x.y) < 0.9 else Vector((1, 0, 0))
    y = u.cross(x).normalized(); z = x.cross(y)
    M = Matrix((x, y, z)).transposed().to_4x4(); M.translation = (p0 + p1) / 2
    ob.matrix_world = M
    return ob


def rod(name, p0, p1, r, m, verts=12, caps=True):
    return cyl(name, p0, p1, r, m, verts=verts, caps=caps)


def save_img(name, arr):
    """arr HxWx3/4 float 0..1 (row 0 = top) -> PNG in GEN; returns path"""
    os.makedirs(GEN, exist_ok=True)
    h, w = arr.shape[:2]
    if arr.shape[2] == 3:
        arr = np.concatenate([arr, np.ones((h, w, 1), np.float32)], 2)
    im = bpy.data.images.new(name, w, h, alpha=True)
    im.pixels.foreach_set(np.ascontiguousarray(np.flipud(arr)).astype(np.float32).ravel())
    p = os.path.join(GEN, name + ".png")
    im.filepath_raw = p; im.file_format = "PNG"; im.save()
    bpy.data.images.remove(im)
    return p


def height_to_normal(hgt, strength=2.0):
    """height map (HxW, row 0 = top) -> OpenGL tangent-space normal map RGB"""
    gy, gx = np.gradient(hgt.astype(np.float32))
    nx, ny = -gx * strength, gy * strength   # row 0 is top -> +v is up: flip gy sign
    nz = np.ones_like(nx)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz)
    return np.stack([(nx / ln) * 0.5 + 0.5, (ny / ln) * 0.5 + 0.5, (nz / ln) * 0.5 + 0.5], 2)


def skirt(name, p0, p1, nrm, ztop, zbot, m, amp=0.012, period=0.13, gap=0.012):
    """pleated fabric skirt hanging along p0->p1 (xy), offset outward along nrm (xy unit)"""
    p0, p1, n = Vector((p0[0], p0[1], 0)), Vector((p1[0], p1[1], 0)), Vector((nrm[0], nrm[1], 0))
    L = (p1 - p0).length
    N = max(4, int(L / period * 6))
    bm = bmesh.new()
    top, bot = [], []
    for i in range(N + 1):
        t = i / N
        off = gap + amp * (0.5 + 0.33 * math.sin(2 * math.pi * t * L / period) + 0.17 * math.sin(2 * math.pi * t * L / (period * 2.7) + 1.3))
        q = p0 + (p1 - p0) * t + n * off
        top.append(bm.verts.new((q.x, q.y, ztop)))
        q2 = p0 + (p1 - p0) * t + n * (off + 0.004)
        bot.append(bm.verts.new((q2.x, q2.y, zbot)))
    for i in range(N):
        bm.faces.new((bot[i], bot[i + 1], top[i + 1], top[i]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    # make sure normals face outward
    f0 = bm.faces[0] if hasattr(bm.faces, "__getitem__") else None
    bm.faces.ensure_lookup_table()
    if bm.faces[0].normal.dot(n) < 0:
        bmesh.ops.reverse_faces(bm, faces=bm.faces)
    ob = mk(name, bm, m)
    _sharp(ob, 80)
    so = ob.modifiers.new("solid", "SOLIDIFY"); so.thickness = 0.003; so.offset = -1
    return ob


def tray(name, L, W, H, m, t=0.004, taper=0.03, bev=0.012):
    """open-top tapered tray / bin (L along x, W along y), bottom at z=0"""
    bm = bmesh.new()
    def ring(l, w, z):
        return [bm.verts.new((sx * l / 2, sy * w / 2, z)) for sx, sy in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    ob_ = ring(L - taper, W - taper, 0)
    ot = ring(L, W, H)
    it = ring(L - 2 * t, W - 2 * t, H)
    ib = ring(L - taper - 2 * t, W - taper - 2 * t, t)
    bm.faces.new(list(reversed(ob_)))
    for a, b in ((ob_, ot), (ot, it), (it, ib)):
        for i in range(4):
            j = (i + 1) % 4
            bm.faces.new((a[i], a[j], b[j], b[i]))
    bm.faces.new(ib)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    ob = mk(name, bm, m)
    bevel(ob, bev, 3, angle=30)
    return ob


# ------------------------------------------------------------------------------------------------ 1 magnetometer
def build_magnetometer():
    reset()
    P = mat("Plastic_PanelGrey", (0.28, 0.295, 0.31), 0.4)
    K = mat("Plastic_BlackTrim", (0.02, 0.02, 0.022), 0.45)
    A = mat("Alumin_Extrusion", (0.82, 0.83, 0.85), 0.28, 1.0)
    L = mat("Light_ZoneLED", (0.05, 0.4, 0.1), 0.3, emission=(0.15, 1.0, 0.3), emit_strength=6.0)
    D = mat("Light_Display", (0.02, 0.05, 0.08), 0.15, emission=(0.2, 0.55, 1.0), emit_strength=2.0)
    o = []
    xi, xo = 0.38, 0.47           # panel inner / outer face (passage 0.76 m)
    part = []
    part.append(box("panel", xi, xo, -0.345, 0.345, 0.05, 2.06, P, 0.012, 3))
    for y0, y1 in ((-0.372, -0.343), (0.343, 0.372)):          # aluminium edge extrusions
        part.append(box("edge", xi - 0.004, xo + 0.004, y0, y1, 0.05, 2.06, A, 0.006, 2))
        part.append(box("edgegroove", xi + 0.012, xo - 0.012, y0 - 0.002, y1 + 0.002, 0.05, 2.06, K, 0.002, 1))
    for zc in (0.62, 1.34):                                     # panel joints
        part.append(box("seam", xi - 0.0025, xo + 0.0025, -0.343, 0.343, zc - 0.004, zc + 0.004, K, 0.002, 1))
    part.append(box("foot", xi - 0.03, xo + 0.03, -0.375, 0.375, 0.0, 0.05, K, 0.012, 3))
    for yy in (-0.33, 0.33):                                    # levelling feet bolts
        part.append(cyl("bolt", (0.425, yy, 0.05), (0.425, yy, 0.062), 0.012, A, verts=12))
    for i in range(9):                                          # zone LED column on the entry edge
        z = 0.32 + i * 0.19
        part.append(box("led", 0.41, 0.44, -0.379, -0.37, z, z + 0.11, L, 0.002, 1))
    part.append(box("corner", xi - 0.008, xo + 0.008, -0.376, 0.376, 2.02, 2.07, K, 0.008, 2))
    o += part + [mirror_x(p_) for p_ in part]
    # header beam + aluminium caps
    o.append(box("header", -0.47, 0.47, -0.345, 0.345, 2.07, 2.17, P, 0.012, 3))
    for y0, y1 in ((-0.372, -0.343), (0.343, 0.372)):
        o.append(box("hedge", -0.475, 0.475, y0, y1, 2.065, 2.175, A, 0.006, 2))
    o.append(box("hseam", -0.36, 0.36, -0.347, 0.347, 2.063, 2.071, K, 0.002, 1))
    # control unit on the header, sloped keypad/display face toward -y (entry / operator side)
    cu = prism("ctrl", [(-0.17, 0.0), (0.13, 0.0), (0.13, 0.085), (-0.09, 0.085), (-0.17, 0.02)], -0.19, 0.19, K, 0.008, 2)
    cu.rotation_euler = (0, 0, R(90)); cu.location = (0, 0, 2.175)
    # prism profile is in its xz plane: after +90 deg about z, profile x -> world y (front at -y)
    o.append(cu)
    sl = math.atan2(0.065, 0.08)
    mid_y, mid_z = (-0.17 - 0.09) / 2, 2.175 + (0.02 + 0.085) / 2
    nrm = Vector((0, -math.sin(sl), math.cos(sl)))
    sdir = Vector((0, math.cos(sl), math.sin(sl)))
    c0 = Vector((0, mid_y, mid_z))
    o.append(boxc("bezel", tuple(c0 + nrm * 0.001 + Vector((-0.06, 0, 0))), (0.22, 0.085, 0.004), K, 0.001, 1, rot=(sl, 0, 0)))
    o.append(boxc("display", tuple(c0 + nrm * 0.0025 + Vector((-0.06, 0, 0))), (0.19, 0.065, 0.003), D, 0.0008, 1, rot=(sl, 0, 0)))
    for i in range(4):
        c = c0 + nrm * 0.004 + sdir * ((i // 2 - 0.5) * 0.034) + Vector((0.085 + (i % 2) * 0.04, 0, 0))
        o.append(boxc("key", tuple(c), (0.028, 0.022, 0.007), A, 0.002, 1, rot=(sl, 0, 0)))
    o.append(box("vent", -0.12, 0.12, 0.06, 0.12, 2.258, 2.262, A, 0.001, 1))
    # power cable from the right foot
    o.append(ptube("cable", [(0.44, 0.37, 0.03), (0.44, 0.395, 0.012), (0.41, 0.425, 0.009), (0.3, 0.432, 0.009)], 0.008, K, 8))
    finish("magnetometer", o, source="procedural", licence="n/a (procedural)", author=AUTHOR,
           notes="walk-through metal detector arch; passage 0.76 m wide x 2.02 m clear; entry side + display/keypad "
                 "face -y; zone LED columns on the entry edges (Light_ZoneLED), control unit display Light_Display",
           tri_budget=60000)


# ------------------------------------------------------------------------------------------------ 2 screening_table
def build_screening_table():
    reset()
    LAM = mat("Plastic_Laminate", (0.6, 0.61, 0.6), 0.32)
    EDG = mat("Plastic_EdgeBand", (0.03, 0.03, 0.032), 0.4)
    ST = mat("Steel_Frame", (0.05, 0.052, 0.056), 0.4, 0.75)
    RB = mat("Rubber_Feet", (0.015, 0.015, 0.015), 0.85)
    TR = mat("Plastic_Tray", (0.16, 0.17, 0.19), 0.48)
    o = []
    o.append(box("core", -0.9, 0.9, -0.375, 0.375, 0.712, 0.745, EDG, 0.006, 3))
    o.append(box("lam", -0.895, 0.895, -0.37, 0.37, 0.744, 0.7475, LAM, 0.0015, 1))
    # apron (40x20 steel) under the top
    for yy in (-0.33, 0.33):
        o.append(box("rail", -0.86, 0.86, yy - 0.01, yy + 0.01, 0.672, 0.712, ST, 0.003, 2))
    for xx in (-0.86, -0.3, 0.3, 0.86):
        o.append(box("xrail", xx - 0.01, xx + 0.01, -0.33, 0.33, 0.682, 0.712, ST, 0.003, 2))
    # folding leg frames at both ends
    for sx in (-1, 1):
        x = sx * 0.76
        for yy in (-0.3, 0.3):
            o.append(rod("leg", (x, yy, 0.025), (x, yy, 0.69), 0.016, ST, 12))
            o.append(cyl("foot", (x, yy, 0.0), (x, yy, 0.03), 0.019, RB, verts=12))
            o.append(box("hinge", x - 0.025, x + 0.025, yy - 0.025, yy + 0.025, 0.665, 0.69, ST, 0.004, 2))
        o.append(rod("cross", (x, -0.3, 0.13), (x, 0.3, 0.13), 0.012, ST, 10))
        o.append(rod("cross2", (x, -0.3, 0.6), (x, 0.3, 0.6), 0.011, ST, 10))
        # folding brace leg -> apron
        o.append(ptube("brace", [(x, 0.0, 0.6), (x - sx * 0.2, 0.0, 0.64), (x - sx * 0.34, 0.0, 0.672)], 0.008, ST, 8))
        o.append(box("lock", x - sx * 0.12 - 0.02, x - sx * 0.12 + 0.02, -0.012, 0.012, 0.62, 0.66, ST, 0.003, 1))
    # screening trays (operator works from -y; passenger belongings move along +x)
    t1 = tray("tray1", 0.6, 0.42, 0.095, TR); t1.location = (-0.42, 0.02, 0.7475); t1.rotation_euler = (0, 0, R(2))
    t2 = tray("tray2", 0.6, 0.42, 0.095, TR); t2.location = (-0.42, 0.02, 0.7555); t2.rotation_euler = (0, 0, R(-1.5))
    t3 = tray("tray3", 0.6, 0.42, 0.095, TR); t3.location = (0.38, -0.03, 0.7475); t3.rotation_euler = (0, 0, R(-6))
    o += [t1, t2, t3]
    # small item bowl
    b = lathe("bowl", [(0.0, 0.0), (0.07, 0.0), (0.1, 0.05), (0.095, 0.05), (0.066, 0.006), (0.0, 0.006)], TR, 24)
    b.location = (0.0, 0.2, 0.7475); o.append(b)
    finish("screening_table", o, author=AUTHOR,
           notes="steel-frame folding table with laminate top + black edge band, 3 grey screening trays + bowl; "
                 "operator side -y, items move along +x", tri_budget=60000)


# ------------------------------------------------------------------------------------------------ deck system (riser / stage)
def deck_module(o, x0, x1, y0, y1, H, PLY, AL):
    g = 0.002
    o.append(box("dframe", x0 + g, x1 - g, y0 + g, y1 - g, H - 0.1, H - 0.004, AL, 0.004, 2))
    o.append(box("dply", x0 + 0.014, x1 - 0.014, y0 + 0.014, y1 - 0.014, H - 0.02, H, PLY, 0.002, 1))


def deck_legs(o, xs, ys, H, ST, skip=()):
    for x in xs:
        for y in ys:
            if any(a[0] <= x <= a[1] and a[2] <= y <= a[3] for a in skip):
                continue
            o.append(rod("leg", (x, y, 0.012), (x, y, H - 0.1), 0.024, ST, 10))
            o.append(box("bplate", x - 0.06, x + 0.06, y - 0.06, y + 0.06, 0.0, 0.008, ST, 0.002, 1))
            o.append(rod("screw", (x, y, 0.008), (x, y, 0.09), 0.016, ST, 8))
            o.append(box("lhead", x - 0.035, x + 0.035, y - 0.035, y + 0.035, H - 0.16, H - 0.1, ST, 0.004, 1))


def stair_unit(o, x0, x1, yb, yt, H, n, PLY, FAB, TAPE, AL, axis="y"):
    """stair from ground at yb up to the deck edge at yt (n risers); axis y: steps rise toward +y if yt>yb"""
    h = H / n
    g = (yt - yb) / (n - 1)
    for i in range(1, n):
        ya = yb + (i - 1) * g
        lo, hi = sorted((ya, yt))
        o.append(box("sblk", x0 + 0.01, x1 - 0.01, lo, hi, 0.0, i * h - 0.022, FAB, 0.004, 1))
        tlo, thi = sorted((ya - 0.015 * math.copysign(1, g), ya + g))
        o.append(box("tread", x0, x1, tlo, thi, i * h - 0.024, i * h, PLY, 0.003, 2))
        nlo, nhi = sorted((ya - 0.015 * math.copysign(1, g), ya + 0.04 * math.copysign(1, g)))
        o.append(box("nosing", x0 + 0.03, x1 - 0.03, nlo, nhi, i * h, i * h + 0.0015, TAPE, 0.0005, 1))
    sg = math.copysign(1, g)
    for xx in (x0 - 0.008, x1 + 0.008):                        # aluminium side stringers
        o.append(beam("stringer", (xx, yb + 0.05 * sg, 0.07), (xx, yt - 0.02 * sg, H - 0.12), 0.014, 0.12, AL, 0.003))
        o.append(box("sfoot", xx - 0.03, xx + 0.03, yb - 0.02 if sg > 0 else yb - 0.1, yb + 0.1 if sg > 0 else yb + 0.02,
                     0.0, 0.03, AL, 0.004, 1))
    return o


def stringer_fix(ob, x0, x1):
    pass


def rail_post(o, x, y, zb, zt, ST):
    o.append(rod("post", (x, y, zb), (x, y, zt), 0.0242, ST, 10))
    o.append(cyl("pcap", (x, y, zt), (x, y, zt + 0.012), 0.026, ST, verts=10))


def build_press_riser():
    reset()
    H = 1.0
    PLY = mat("Plywood_Deck", (0.5, 0.4, 0.3), 0.6, tex="plywood", uv_scale=0.5)
    AL = mat("Alumin_DeckFrame", (0.78, 0.79, 0.8), 0.32, 1.0)
    ST = mat("Steel_Scaffold", (0.62, 0.63, 0.64), 0.4, 1.0, tex="Metal032", uv_scale=1.0)
    FAB = mat("Fabric_Skirt", (0.012, 0.012, 0.013), 0.92, tex=LINEN, uv_scale=3.0)
    TAPE = mat("Plastic_Tape", (0.85, 0.62, 0.02), 0.55)
    o = []
    # modules 2 x 1 m; front-right 1 x 1 m slot holds the stair (keeps the 6 x 3 footprint)
    for (x0, x1) in ((-3, -1), (-1, 1), (1, 3)):
        for (y0, y1) in ((-0.5, 0.5), (0.5, 1.5)):
            deck_module(o, x0, x1, y0, y1, H, PLY, AL)
    deck_module(o, -3, -1, -1.5, -0.5, H, PLY, AL)
    deck_module(o, -1, 1, -1.5, -0.5, H, PLY, AL)
    deck_module(o, 1, 2, -1.5, -0.5, H, PLY, AL)
    deck_legs(o, (-2.94, -1.0, 1.0, 1.94, 2.94), (-1.44, -0.5, 0.5, 1.44), H, ST, skip=((2.0, 3.5, -2, -0.6),))
    # stair in the slot x 2..3, ground at y=-1.5 up to the deck at y=-0.5 (5 risers of 0.2 m)
    stair_unit(o, 2.03, 2.97, -1.5, -0.5, H, 5, PLY, FAB, TAPE, AL)
    # skirts (front, sides, back, slot faces)
    zt, zb = H - 0.006, 0.015
    o.append(skirt("sk_f", (-3, -1.5), (2, -1.5), (0, -1), zt, zb, FAB))
    o.append(skirt("sk_b", (3, 1.5), (-3, 1.5), (0, 1), zt, zb, FAB))
    o.append(skirt("sk_l", (-3, 1.5), (-3, -1.5), (-1, 0), zt, zb, FAB))
    o.append(skirt("sk_r", (3, -0.5), (3, 1.5), (1, 0), zt, zb, FAB))
    o.append(skirt("sk_s1", (2, -1.5), (2, -0.5), (1, 0), zt, zb, FAB, gap=0.004))
    o.append(skirt("sk_s2", (2, -0.5), (3, -0.5), (0, -1), zt, H - 0.2, FAB, gap=0.004))
    # guard rail: back + both sides (+ stair sides), scaffold tube, posts clamped to the deck edge
    zr1, zr2 = H + 1.0, H + 0.5
    post_xy = [(-2.95, 1.53), (-1.0, 1.53), (1.0, 1.53), (2.95, 1.53),
               (-3.03, 0.0), (-3.03, -1.45), (3.03, 0.5), (3.03, -0.45), (1.97, -1.45), (1.97, -0.55)]
    for (x, y) in post_xy:
        rail_post(o, x, y, H - 0.09, zr1, ST)
        o.append(box("clamp", x - 0.035, x + 0.035, y - 0.035, y + 0.035, H - 0.08, H - 0.02, ST, 0.005, 1))
    for z in (zr1, zr2):
        o.append(rod("rb", (-2.95, 1.53, z), (2.95, 1.53, z), 0.024, ST, 10))
        o.append(rod("rl", (-3.03, 1.53, z), (-3.03, -1.45, z), 0.024, ST, 10))
        o.append(rod("rr", (3.03, 1.53, z), (3.03, -0.45, z), 0.024, ST, 10))
        o.append(rod("rs", (1.97, -1.45, z), (1.97, -0.55, z), 0.024, ST, 10))
    for x in (-2.95, 2.95):
        o.append(cyl("coupler", (x, 1.53, zr1 - 0.04), (x, 1.53, zr1 + 0.04), 0.032, ST, verts=10))
    # stair handrail on the open (x=3) side
    rail_post(o, 3.03, -1.48, 0.0, 0.95, ST)
    o.append(box("sbase", 2.99, 3.07, -1.52, -1.44, 0.0, 0.01, ST, 0.002, 1))
    for dz in (0.95, 0.5):
        o.append(rod("srail", (3.03, -1.48, dz), (3.03, -0.45, H + dz), 0.022, ST, 10))
    # toe boards (black) on back + sides
    for (a, b) in (((-3.0, 1.505), (3.0, 1.53)), ((-3.05, -1.5), (-3.02, 1.5)), ((3.02, -0.5), (3.05, 1.5))):
        o.append(box("toe", a[0], b[0], a[1], b[1], H, H + 0.15, FAB, 0.003, 1))
    # gaffer-tape camera marks on the deck
    marks = [(-2.2, -0.9, 0), (-0.6, -0.9, 0), (0.9, -0.9, 0), (-1.4, 0.4, 1), (0.3, 0.4, 1)]
    for (x, y, k) in marks:
        o.append(box("tm1", x - 0.15, x + 0.15, y - 0.024, y + 0.024, H, H + 0.0015, TAPE, 0.0005, 1))
        o.append(box("tm2", x - 0.024, x + 0.024, y - 0.15, y + 0.15, H, H + 0.0015, TAPE, 0.0005, 1))
    o.append(box("frontline", -2.9, 1.9, -1.32, -1.29, H, H + 0.0015, TAPE, 0.0005, 1))
    o = [x for x in o if x is not None]
    o = list(dict.fromkeys(o))
    finish("press_riser", o, author=AUTHOR,
           notes="2x1 m stage-deck modules (plywood on aluminium frames) at 1.00 m on scaffold-tube legs, black pleated "
                 "skirt, stair (5 x 0.2 m risers) built into the front-right 1x1 m slot (front = -y, x 2..3), "
                 "1.0 m guard rail on back + sides + stair sides, yellow tape camera marks. Bounds z ~2.03 m because "
                 "of the guard rail (deck top = 1.00 m)", tri_budget=60000)


# ------------------------------------------------------------------------------------------------ 4 market_stall
def canvas_grid(name, nx, ny, fpos, mats_by_col, solid=0.003):
    """grid canvas: fpos(u, v) -> (x, y, z) with u, v in 0..1; column material = mats_by_col(i)"""
    bm = bmesh.new()
    V = [[bm.verts.new(fpos(i / nx, j / ny)) for i in range(nx + 1)] for j in range(ny + 1)]
    for j in range(ny):
        for i in range(nx):
            f = bm.faces.new((V[j][i], V[j][i + 1], V[j + 1][i + 1], V[j + 1][i]))
            f.material_index = mats_by_col(i)
    me = bpy.data.meshes.new(name)
    bm.normal_update(); bm.to_mesh(me); bm.free()
    ob = link(bpy.data.objects.new(name, me))
    return ob


def build_market_stall():
    reset()
    WD = mat("Wood_Frame", (0.45, 0.33, 0.22), 0.7, tex="plywood", tint=(1.05, 0.95, 0.85), uv_scale=1.0)
    BD = mat("Wood_Boards", (0.4, 0.3, 0.2), 0.75, tex="wood_shutter", uv_scale=0.8)
    RED = mat("Fabric_StripeRed", (0.42, 0.025, 0.03), 0.85, tex=LINEN, uv_scale=3.0)
    WHT = mat("Fabric_StripeWhite", (0.78, 0.76, 0.7), 0.85, tex=LINEN, uv_scale=3.0)
    ST = mat("Steel_Fixings", (0.3, 0.3, 0.31), 0.45, 1.0)
    o = []
    xs = (-1.42, 1.42)
    yf, yb = -0.82, 0.82
    hf, hb = 2.2, 2.45
    for x in xs + (0.0,):
        if x != 0.0:
            o.append(box("postf", x - 0.035, x + 0.035, yf - 0.035, yf + 0.035, 0.0, hf, WD, 0.006, 2))
        o.append(box("postb", x - 0.035, x + 0.035, yb - 0.035, yb + 0.035, 0.0, hb, WD, 0.006, 2))
    # top frame: front + back beams, side rails, rafters
    o.append(box("beamf", -1.5, 1.5, yf - 0.03, yf + 0.03, hf - 0.1, hf, WD, 0.005, 2))
    o.append(box("beamb", -1.5, 1.5, yb - 0.03, yb + 0.03, hb - 0.1, hb, WD, 0.005, 2))
    for x in (-1.42, -0.71, 0.0, 0.71, 1.42):
        o.append(beam("rafter", (x, yf - 0.12, hf + 0.02), (x, yb + 0.12, hb + 0.02), 0.05, 0.07, WD, 0.005))
    # side braces (knee braces)
    for x in xs:
        o.append(beam("kb", (x, yf + 0.03, hf - 0.45), (x, yf + 0.4, hf - 0.08), 0.045, 0.045, WD, 0.004))
        o.append(beam("kb2", (x, yb - 0.03, hb - 0.45), (x, yb - 0.4, hb - 0.08), 0.045, 0.045, WD, 0.004))
        o.append(beam("srail", (x, yf, 0.32), (x, yb, 0.32), 0.05, 0.07, WD, 0.005))
    # counter (front) + lower shelf + front board skirt
    for k in range(4):
        y0 = -0.97 + k * 0.142
        o.append(box("ctop", -1.5, 1.5, y0, y0 + 0.136, 0.86, 0.895, BD, 0.006, 2))
    o.append(box("cbear", -1.48, 1.48, -0.86, -0.4, 0.81, 0.86, WD, 0.005, 2))
    for k in range(3):
        y0 = -0.78 + k * 0.142
        o.append(box("shelf", -1.4, 1.4, y0, y0 + 0.136, 0.32 + 0.035, 0.32 + 0.06, BD, 0.005, 2))
    n = 20
    for k in range(n):
        x0 = -1.45 + k * 2.9 / n
        o.append(box("fboard", x0 + 0.003, x0 + 2.9 / n - 0.003, -0.885, -0.865, 0.08, 0.81, BD, 0.004, 2))
    o.append(box("fbatten", -1.45, 1.45, -0.905, -0.885, 0.62, 0.7, WD, 0.004, 2))
    o.append(box("fbatten2", -1.45, 1.45, -0.905, -0.885, 0.14, 0.22, WD, 0.004, 2))
    # produce crates on the counter (slatted)
    for (cx, cy, rz) in ((-0.9, -0.66, 3), (-0.2, -0.64, -2), (0.55, -0.66, 4)):
        parts = []
        for zz in (0.0, 0.11):
            for sy in (-1, 1):
                parts.append(box("cs", -0.25, 0.25, sy * 0.19 - 0.006, sy * 0.19 + 0.006, zz + 0.01, zz + 0.08, BD, 0.003, 1))
            for sx in (-1, 1):
                parts.append(box("cs", sx * 0.25 - 0.006, sx * 0.25 + 0.006, -0.19, 0.19, zz + 0.01, zz + 0.08, BD, 0.003, 1))
        for sx in (-1, 1):
            for sy in (-1, 1):
                parts.append(box("cc", sx * 0.24 - 0.012, sx * 0.24 + 0.012, sy * 0.18 - 0.012, sy * 0.18 + 0.012, 0.0, 0.2, WD, 0.003, 1))
        parts.append(box("cb", -0.25, 0.25, -0.19, 0.19, 0.0, 0.012, BD, 0.002, 1))
        tm = Matrix.Translation((cx, cy, 0.895)) @ Euler((R(-8), 0, R(rz))).to_matrix().to_4x4()
        for p_ in parts:
            p_.matrix_world = tm @ p_.matrix_world
        o += parts
    # striped canvas roof: stripes run front-back, 12 stripes across x
    ns = 12
    x0, x1 = -1.56, 1.56
    yF, yB = -1.02, 0.95
    zF, zB = hf + 0.1, hb + 0.1
    raf = [-1.42, -0.71, 0.0, 0.71, 1.42]
    def roof(u, v):
        x = x0 + (x1 - x0) * u
        y = yF + (yB - yF) * v
        z = zF + (zB - zF) * v
        # sag between rafters
        for a, b in zip(raf, raf[1:]):
            if a <= x <= b:
                z -= 0.035 * math.sin(math.pi * (x - a) / (b - a)) * math.sin(math.pi * min(1, max(0, (y - yf) / (yb - yf))))
        return (x, y, z)
    cv = canvas_grid("roof", ns * 4, 14, roof, lambda i: (i // 4) % 2)
    cv.data.materials.append(RED); cv.data.materials.append(WHT)
    so = cv.modifiers.new("solid", "SOLIDIFY"); so.thickness = 0.003
    _sharp(cv, 60); o.append(cv)
    # scalloped front valance (one scallop per stripe)
    def val(u, v):
        x = x0 + (x1 - x0) * u
        k = (u * ns) % 1.0
        drop = 0.16 + 0.07 * math.sin(math.pi * k)
        z = zF - drop * (1 - v)
        return (x, yF - 0.004 - 0.01 * (1 - v), z)
    vl = canvas_grid("valance", ns * 8, 2, val, lambda i: (i // 8) % 2)
    vl.data.materials.append(RED); vl.data.materials.append(WHT)
    so = vl.modifiers.new("solid", "SOLIDIFY"); so.thickness = 0.003
    _sharp(vl, 60); o.append(vl)
    # side valances (straight, red)
    for sx in (-1, 1):
        o.append(prism("sval", [(yF, zF), (yB, zB), (yB, zB - 0.16), (yF, zF - 0.16)], -0.0015, 0.0015, RED, 0.0, 1))
        o[-1].rotation_euler = (0, 0, R(90)); o[-1].location = (sx * (x1 + 0.002), 0, 0)
    # canvas ties / brackets
    for x in raf:
        o.append(box("brk", x - 0.03, x + 0.03, yf - 0.04, yf + 0.04, hf - 0.02, hf + 0.03, ST, 0.003, 1))
    finish("market_stall", o, author=AUTHOR,
           notes="timber market stall, counter + front boards on -y (customer side), red/white striped canvas roof "
                 "(stripes front-to-back) with scalloped front valance, 3 slatted produce crates", tri_budget=60000)


# ------------------------------------------------------------------------------------------------ generated textures
def quad_uv(name, c, m, uvs=((0, 0), (1, 0), (1, 1), (0, 1))):
    bm = bmesh.new(); uv = bm.loops.layers.uv.verify()
    vs = [bm.verts.new(p) for p in c]; f = bm.faces.new(vs)
    for l, (a, b) in zip(f.loops, uvs):
        l[uv].uv = (a, b)
    return mk(name, bm, m)


PALETTE = [(0.85, 0.2, 0.15), (0.95, 0.75, 0.1), (0.1, 0.35, 0.7), (0.15, 0.55, 0.35), (0.9, 0.9, 0.85),
           (0.08, 0.08, 0.1), (0.95, 0.45, 0.1), (0.55, 0.15, 0.45), (0.3, 0.7, 0.85), (0.85, 0.55, 0.6)]


def draw_poster(img, x0, y0, w, h, rng):
    """abstract fictional poster: colour field + shapes + unreadable bar 'type'"""
    pal = [np.array(c) for c in PALETTE]
    idx = rng.permutation(len(pal))
    bg, c1, c2, c3 = pal[idx[0]], pal[idx[1]], pal[idx[2]], pal[idx[3]]
    sub = img[y0:y0 + h, x0:x0 + w]
    sub[:] = bg
    yy, xx = np.mgrid[0:h, 0:w]
    k = rng.integers(0, 4)
    if k == 0:      # big circle
        cx, cy, r = w * rng.uniform(0.3, 0.7), h * rng.uniform(0.25, 0.5), w * rng.uniform(0.25, 0.4)
        sub[(xx - cx) ** 2 + (yy - cy) ** 2 < r * r] = c1
    elif k == 1:    # diagonal band
        sub[np.abs((xx / w) - (yy / h) * 0.8 - rng.uniform(-0.2, 0.3)) < 0.12] = c1
    elif k == 2:    # blocks
        for _ in range(3):
            a, b = int(rng.uniform(0, 0.6) * w), int(rng.uniform(0.05, 0.6) * h)
            sub[b:b + int(h * rng.uniform(0.1, 0.3)), a:a + int(w * rng.uniform(0.2, 0.5))] = pal[idx[rng.integers(1, 4)]]
    else:           # stripes
        sub[((yy // max(4, int(h * 0.05))) % 2 == 0) & (yy < h * 0.6)] = c1
    # unreadable 'headline' and 'text' bars
    yb = int(h * rng.uniform(0.66, 0.72))
    sub[yb:yb + max(3, int(h * 0.06)), int(w * 0.08):int(w * rng.uniform(0.6, 0.92))] = c2
    for i in range(rng.integers(2, 5)):
        y = yb + int(h * 0.1) + i * max(3, int(h * 0.035))
        if y + 2 < h:
            sub[y:y + max(1, int(h * 0.012)), int(w * 0.08):int(w * rng.uniform(0.4, 0.85))] = c3 * 0.6 + bg * 0.4
    # paper edge shading
    sub[:2, :] *= 0.8; sub[-2:, :] *= 0.8; sub[:, :2] *= 0.8; sub[:, -2:] *= 0.8


def gen_poster_wall(name, W, H, seed, gap=6):
    rng = np.random.default_rng(seed)
    img = np.ones((H, W, 3), np.float32) * np.array([0.62, 0.6, 0.55], np.float32)
    x = 0
    while x < W - 40:
        pw = int(min(W - x, rng.integers(int(W * 0.1), int(W * 0.17))))
        y = int(rng.integers(0, int(H * 0.04)))
        while y < H - 60:
            ph = int(min(pw * rng.uniform(1.25, 1.45), H - y))
            if ph > 60 and pw > 40:
                draw_poster(img, x + gap // 2, y, pw - gap, ph - gap // 2, rng)
            y += ph + int(rng.integers(0, 8))
        x += pw
    n = rng.normal(0, 0.025, (H, W, 1)).astype(np.float32)
    v = np.linspace(0.82, 1.0, H, dtype=np.float32)[:, None, None][::-1]   # grime toward the bottom
    img = np.clip(img * (1 + n) * v[::-1], 0, 1)
    return save_img(name, img)


def gen_grille(name, n=12, res=512, r=0.38):
    """perforated steel grille tile: staggered round holes -> colour + GL normal"""
    yy, xx = np.mgrid[0:res, 0:res] / res * n
    gy = np.floor(yy); off = (gy % 2) * 0.5
    fx = (xx + off) % 1.0 - 0.5; fy = yy % 1.0 - 0.5
    d = np.sqrt(fx * fx + fy * fy)
    hole = np.clip((r - d) * 25, 0, 1)
    col = np.stack([0.32 - 0.31 * hole] * 3, 2).astype(np.float32)
    nrm = height_to_normal(1 - hole, strength=1.5)
    return save_img(name + "_col", col), save_img(name + "_nrm", nrm.astype(np.float32))


def emissive_from_tex(m, strength=1.5):
    nt = m.node_tree; b = nt.nodes.get("Principled BSDF")
    tx = [n for n in nt.nodes if n.type == "TEX_IMAGE"][0]
    nt.links.new(tx.outputs["Color"], b.inputs["Emission Color"])
    b.inputs["Emission Strength"].default_value = strength
    return m


def extrude_xy(name, poly, z0, z1, m, bev=0.01, seg=2):
    """polygon [(x, y), ...] extruded along z"""
    bm = bmesh.new()
    a = [bm.verts.new((x, y, z0)) for (x, y) in poly]
    b = [bm.verts.new((x, y, z1)) for (x, y) in poly]
    bm.faces.new(list(reversed(a))); bm.faces.new(b)
    for i in range(len(poly)):
        j = (i + 1) % len(poly)
        bm.faces.new((a[i], a[j], b[j], b[i]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    ob = mk(name, bm, m)
    return bevel(ob, bev, seg)


# ------------------------------------------------------------------------------------------------ 5 event_tent
def build_event_tent():
    reset()
    FAB = mat("Fabric_Canopy", (0.8, 0.8, 0.78), 0.85, tex=LINEN, uv_scale=3.0)
    AL = mat("Alumin_Frame", (0.8, 0.81, 0.82), 0.3, 1.0)
    PL = mat("Plastic_Brackets", (0.025, 0.025, 0.027), 0.5)
    ST = mat("Steel_FootPlate", (0.12, 0.12, 0.13), 0.5, 0.8)
    o = []
    c = 1.46; ze = 2.18; zs = 1.8; peak = 3.1; e = 1.5
    for sx in (-1, 1):
        for sy in (-1, 1):
            x, y = sx * c, sy * c
            o.append(box("leg_lo", x - 0.017, x + 0.017, y - 0.017, y + 0.017, 0.02, 1.35, AL, 0.004, 2))
            o.append(box("leg_up", x - 0.021, x + 0.021, y - 0.021, y + 0.021, 1.25, ze - 0.04, AL, 0.004, 2))
            o.append(box("collar", x - 0.025, x + 0.025, y - 0.025, y + 0.025, 1.25, 1.31, PL, 0.005, 2))
            o.append(box("button", x - sx * 0.026, x - sx * 0.02, y - 0.006, y + 0.006, 1.28, 1.3, ST, 0.001, 1))
            o.append(box("foot", x - 0.07, x + 0.07, y - 0.07, y + 0.07, 0.0, 0.008, ST, 0.003, 1))
            o.append(box("footb", x - 0.025, x + 0.025, y - 0.025, y + 0.025, 0.008, 0.05, PL, 0.004, 2))
            o.append(cyl("weight", (x, y, 0.008), (x, y, 0.15), 0.11, PL, verts=20))
            o.append(cyl("weightlip", (x, y, 0.15), (x, y, 0.165), 0.095, PL, verts=20))
            o.append(box("corner", x - 0.035, x + 0.035, y - 0.035, y + 0.035, ze - 0.06, ze + 0.03, PL, 0.008, 2))
            o.append(box("slider", x - 0.03, x + 0.03, y - 0.03, y + 0.03, zs - 0.03, zs + 0.04, PL, 0.006, 2))
    # scissor trusses: 2 X-modules per side
    def scissor(a, b):
        a, b = Vector(a), Vector(b)
        for k in range(2):
            p = a + (b - a) * (k / 2); q = a + (b - a) * ((k + 1) / 2)
            o.append(beam("sx1", (p.x, p.y, ze - 0.02), (q.x, q.y, zs + 0.01), 0.012, 0.026, AL, 0.002))
            o.append(beam("sx2", (p.x, p.y, zs + 0.01), (q.x, q.y, ze - 0.02), 0.012, 0.026, AL, 0.002))
            m_ = (p + q) / 2
            dn = Vector((-(b - a).y, (b - a).x, 0)).normalized()
            pc = Vector((m_.x, m_.y, (ze + zs) / 2))
            o.append(cyl("pivot", tuple(pc - dn * 0.014), tuple(pc + dn * 0.014), 0.009, ST, verts=10))
        mid = (a + b) / 2
        for zz in (ze - 0.02, zs + 0.01):
            o.append(box("joint", mid.x - 0.025, mid.x + 0.025, mid.y - 0.025, mid.y + 0.025, zz - 0.025, zz + 0.025, PL, 0.005, 2))
    corners = [(-c, -c), (c, -c), (c, c), (-c, c)]
    for i in range(4):
        scissor(corners[i], corners[(i + 1) % 4])
    # roof rafters to the centre hub + centre pole
    hub = Vector((0, 0, peak - 0.12))
    for (x, y) in corners + [(0, -c), (c, 0), (0, c), (-c, 0)]:
        o.append(beam("rafter", (x * 0.98, y * 0.98, ze + 0.02), hub, 0.014, 0.024, AL, 0.002))
    o.append(cyl("hub", hub - Vector((0, 0, 0.04)), hub + Vector((0, 0, 0.04)), 0.05, PL, verts=16))
    o.append(cyl("cpole", (0, 0, ze - 0.05), hub - Vector((0, 0, 0.04)), 0.014, AL, verts=10))
    # canopy: 4 sagging triangular faces (grid), eave at ze, peak at 'peak'
    nu, nr = 16, 10
    bm = bmesh.new()
    P = Vector((0, 0, peak))
    eav = [Vector((-e, -e, ze + 0.01)), Vector((e, -e, ze + 0.01)), Vector((e, e, ze + 0.01)), Vector((-e, e, ze + 0.01))]
    top = bm.verts.new(P)
    for f_ in range(4):
        A, B = eav[f_], eav[(f_ + 1) % 4]
        rows = []
        for j in range(nr):
            t = j / nr
            row = []
            for i in range(nu + 1):
                u = i / nu
                q = (A + (B - A) * u) * (1 - t) + P * t
                sag = 0.05 * math.sin(math.pi * u) * math.sin(math.pi * min(1.0, t * 1.15)) * (1 - t)
                q = q - Vector((0, 0, sag))
                row.append(bm.verts.new(q))
            rows.append(row)
        for j in range(nr - 1):
            for i in range(nu):
                bm.faces.new((rows[j][i], rows[j][i + 1], rows[j + 1][i + 1], rows[j + 1][i]))
        for i in range(nu):
            bm.faces.new((rows[-1][i], rows[-1][i + 1], top))
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-4)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    can = mk("canopy", bm, FAB); _sharp(can, 60)
    so = can.modifiers.new("solid", "SOLIDIFY"); so.thickness = 0.004; so.offset = 1
    o.append(can)
    # peak cap
    o.append(lathe("cap", [(0.09, peak - 0.02), (0.07, peak + 0.03), (0.0, peak + 0.05)], PL, 16))
    # valance 0.25 m (with a hem line)
    for (x0, x1, y0, y1) in ((-e, e, -e - 0.004, -e + 0.0), (-e, e, e, e + 0.004), (-e - 0.004, -e, -e, e), (e, e + 0.004, -e, e)):
        o.append(box("val", x0, x1, y0, y1, ze - 0.24, ze + 0.015, FAB, 0.0015, 1))
    for (x0, x1, y0, y1) in ((-e, e, -e - 0.007, -e - 0.003), (-e, e, e + 0.003, e + 0.007), (-e - 0.007, -e - 0.003, -e, e), (e + 0.003, e + 0.007, -e, e)):
        o.append(box("hem", x0, x1, y0, y1, ze - 0.235, ze - 0.215, FAB, 0.001, 1))
    finish("event_tent", o, author=AUTHOR,
           notes="3x3 m pop-up gazebo: telescopic aluminium legs with foot plates + black leg weights, scissor truss "
                 "sides, rafters to a centre hub, white pyramid canopy (peak 3.1 m) with 0.25 m valance; open on all sides",
           tri_budget=60000)


# ------------------------------------------------------------------------------------------------ 6 bus_shelter
def build_bus_shelter():
    reset()
    ST = mat("Steel_Frame", (0.035, 0.038, 0.042), 0.38, 0.8)
    GL = mat("Glass_Pane", (0.75, 0.82, 0.82), 0.04, 0.0, alpha=0.22)
    poster = gen_poster_wall("bus_ad_poster", 512, 900, 11, gap=0)
    AD = mat("Light_AdPanel", (1, 1, 1), 0.2, tex=dict(color=poster))
    emissive_from_tex(AD, 1.2)
    WD = mat("Wood_Bench", (0.4, 0.3, 0.2), 0.6, tex="plywood", tint=(0.9, 0.75, 0.6), uv_scale=1.5)
    RF = mat("Alumin_Roof", (0.7, 0.71, 0.72), 0.35, 1.0, tex="Metal032", uv_scale=0.7)
    DC = mat("Plastic_Manifest", (0.82, 0.84, 0.85), 0.5)
    o = []
    yb, yf = 0.62, -0.5          # back wall line / front post line
    xs = (-2.0, -0.67, 0.67, 2.0)
    zt = 2.42
    for x in xs:
        o.append(box("post", x - 0.04, x + 0.04, yb - 0.04, yb + 0.04, 0.0, zt, ST, 0.006, 2))
        o.append(box("bplate", x - 0.09, x + 0.09, yb - 0.09, yb + 0.09, 0.0, 0.012, ST, 0.003, 1))
    for x in (-2.0, 2.0):
        o.append(box("fpost", x - 0.04, x + 0.04, yf - 0.04, yf + 0.04, 0.0, zt, ST, 0.006, 2))
        o.append(box("bplate", x - 0.09, x + 0.09, yf - 0.09, yf + 0.09, 0.0, 0.012, ST, 0.003, 1))
    # top rails
    o.append(box("trail_b", -2.0, 2.0, yb - 0.03, yb + 0.03, 2.33, 2.4, ST, 0.005, 2))
    for x in (-2.0, 2.0):
        o.append(box("trail_s", x - 0.03, x + 0.03, yf, yb, 2.33, 2.4, ST, 0.005, 2))
    # glass panes (back: 3 bays, left end: 1) with clamp blocks + manifestation bands
    def pane(x0, x1, y0, y1):
        o.append(box("glass", x0, x1, y0, y1, 0.14, 2.3, GL, 0.003, 1))
        horiz = (x1 - x0) > (y1 - y0)
        for zc in (1.0, 1.5):
            if horiz:
                o.append(box("band", x0 + 0.02, x1 - 0.02, y0 - 0.0006, y1 + 0.0006, zc, zc + 0.05, DC, 0.0, 1))
            else:
                o.append(box("band", x0 - 0.0006, x1 + 0.0006, y0 + 0.02, y1 - 0.02, zc, zc + 0.05, DC, 0.0, 1))
        for zc in (0.3, 2.1):
            if horiz:
                for xc in (x0 + 0.03, x1 - 0.03):
                    o.append(box("clamp", xc - 0.03, xc + 0.03, y0 - 0.012, y1 + 0.012, zc - 0.03, zc + 0.03, ST, 0.004, 1))
            else:
                for yc in (y0 + 0.03, y1 - 0.03):
                    o.append(box("clamp", x0 - 0.012, x1 + 0.012, yc - 0.03, yc + 0.03, zc - 0.03, zc + 0.03, ST, 0.004, 1))
    for a, b in zip(xs, xs[1:]):
        pane(a + 0.05, b - 0.05, yb - 0.006, yb + 0.006)
    pane(-2.006, -1.994, yf + 0.05, yb - 0.05)
    # right end: double-sided illuminated ad panel (blank fictional poster)
    o.append(box("adbox", 1.93, 2.07, yf + 0.05, yb - 0.05, 0.22, 2.24, ST, 0.012, 3))
    y0, y1, z0, z1 = yf + 0.1, yb - 0.1, 0.28, 2.18
    o.append(quad_uv("ad_out", [(2.0705, y0, z0), (2.0705, y1, z0), (2.0705, y1, z1), (2.0705, y0, z1)], AD))
    o.append(quad_uv("ad_in", [(1.9295, y1, z0), (1.9295, y0, z0), (1.9295, y0, z1), (1.9295, y1, z1)], AD))
    # roof: deck + fascia ring + rear gutter + downpipe
    o.append(box("deck", -2.06, 2.06, -0.76, 0.76, 2.44, 2.5, RF, 0.006, 2))
    o.append(box("fas_f", -2.1, 2.1, -0.8, -0.76, 2.42, 2.58, ST, 0.008, 2))
    o.append(box("fas_b", -2.1, 2.1, 0.76, 0.8, 2.42, 2.6, ST, 0.008, 2))
    o.append(box("fas_l", -2.1, -2.06, -0.76, 0.76, 2.42, 2.59, ST, 0.008, 2))
    o.append(box("fas_r", 2.06, 2.1, -0.76, 0.76, 2.42, 2.59, ST, 0.008, 2))
    o.append(box("gutter", -2.06, 2.06, 0.62, 0.76, 2.5, 2.53, ST, 0.004, 1))
    o.append(box("gutlip", -2.06, 2.06, 0.6, 0.62, 2.5, 2.57, ST, 0.004, 1))
    o.append(box("roofpanel", -2.04, 2.04, -0.74, 0.58, 2.51, 2.53, RF, 0.004, 1))
    for x in (-1.34, 0.0, 1.34):
        o.append(box("rib", x - 0.02, x + 0.02, -0.76, 0.62, 2.5, 2.555, ST, 0.004, 1))
    o.append(ptube("downpipe", [(-1.97, 0.7, 2.5), (-1.97, 0.7, 0.15), (-1.97, 0.66, 0.05), (-1.97, 0.6, 0.03)], 0.03, ST, 10))
    # bench: 4 timber slats on 3 cantilever steel brackets from the back wall
    for x in (-1.2, 0.0, 1.2):
        o.append(box("bk_arm", x - 0.025, x + 0.025, 0.2, yb - 0.01, 0.39, 0.43, ST, 0.004, 1))
        o.append(beam("bk_strut", (x, yb - 0.02, 0.12), (x, 0.3, 0.41), 0.04, 0.03, ST, 0.003))
        o.append(box("bk_foot", x - 0.035, x + 0.035, yb - 0.06, yb - 0.01, 0.0, 0.43, ST, 0.004, 1))
    for k in range(4):
        y0 = 0.2 + k * 0.092
        o.append(box("slat", -1.45, 1.45, y0, y0 + 0.085, 0.43, 0.465, WD, 0.006, 2))
    finish("bus_shelter", o, author=AUTHOR,
           notes="3-bay glass bus shelter, open side -y (kerb); anthracite steel posts, 4 glass panes (Glass_Pane, alpha "
                 "blend) with manifestation bands, roof deck + fascia + rear gutter + downpipe, timber-slat bench, "
                 "double-sided lit ad panel on the +x end (Light_AdPanel, abstract fictional poster, emissive texture)",
           tri_budget=60000)


# ------------------------------------------------------------------------------------------------ 7 ad_column
def build_ad_column():
    reset()
    poster = gen_poster_wall("ad_column_posters", 2048, 1536, 5)
    PA = mat("Paper_Posters", (1, 1, 1), 0.72, tex=dict(color=poster))
    CI = mat("Steel_CastIronGreen", (0.025, 0.07, 0.045), 0.42, 0.35)
    SB = mat("Stone_Base", (0.3, 0.3, 0.3), 0.6, tex="granite_tile", uv_scale=0.5)
    GD = mat("Steel_Finial", (0.45, 0.36, 0.12), 0.35, 1.0)
    o = []
    o.append(lathe("step", [(0.0, 0.0), (0.66, 0.0), (0.66, 0.07), (0.63, 0.08), (0.0, 0.08)], SB, 48))
    o.append(lathe("base", [(0.0, 0.08), (0.61, 0.08), (0.61, 0.13), (0.59, 0.15), (0.59, 0.2), (0.575, 0.22),
                            (0.575, 0.27), (0.6, 0.29), (0.6, 0.32), (0.0, 0.32)], CI, 48))
    # poster drum with cylindrical UVs
    r, z0, z1, N = 0.556, 0.32, 2.86, 64
    bm = bmesh.new(); uv = bm.loops.layers.uv.verify()
    bot = [bm.verts.new((r * math.cos(2 * math.pi * i / N), r * math.sin(2 * math.pi * i / N), z0)) for i in range(N + 1)]
    top = [bm.verts.new((r * math.cos(2 * math.pi * i / N), r * math.sin(2 * math.pi * i / N), z1)) for i in range(N + 1)]
    for i in range(N):
        f = bm.faces.new((bot[i], bot[i + 1], top[i + 1], top[i]))
        f.smooth = True
        for l, (a, b) in zip(f.loops, ((i / N, 0), ((i + 1) / N, 0), ((i + 1) / N, 1), (i / N, 1))):
            l[uv].uv = (a, b)
    me = bpy.data.meshes.new("drum"); bm.to_mesh(me); bm.free()
    dr = link(bpy.data.objects.new("drum", me)); dr.data.materials.append(PA)
    # merge seam verts by position is not wanted (UV seam) -> keep split
    o.append(dr)
    # cornice + ribbed dome + finial
    o.append(lathe("cornice", [(0.0, 2.85), (0.575, 2.85), (0.575, 2.93), (0.59, 2.94), (0.59, 2.98), (0.62, 3.0),
                               (0.65, 3.04), (0.665, 3.08), (0.665, 3.12), (0.64, 3.13), (0.0, 3.13)], CI, 64))
    prof = []
    for k in range(13):
        t = k / 12
        prof.append((0.6 * math.cos(t * math.pi / 2) ** 0.9 + 0.0001, 3.13 + 0.34 * math.sin(t * math.pi / 2)))
    prof[-1] = (0.0, prof[-1][1])
    o.append(lathe("dome", prof, CI, 64))
    bmr = bmesh.new()
    for k in range(12):
        a = 2 * math.pi * k / 12
        pts = [((pr + 0.008) * math.cos(a), (pr + 0.008) * math.sin(a), pz + 0.004) for (pr, pz) in prof[:-2]]
        ptube_bm(bmr, pts, 0.012, 6)
    bmesh.ops.recalc_face_normals(bmr, faces=bmr.faces)
    o.append(mk("ribs", bmr, CI))
    o.append(lathe("finial", [(0.0, 3.45), (0.07, 3.45), (0.07, 3.47), (0.03, 3.48), (0.03, 3.5), (0.045, 3.52),
                              (0.05, 3.54), (0.045, 3.56), (0.02, 3.575), (0.008, 3.6), (0.0, 3.605)], GD, 24))
    # poster frame bands (top + bottom) and a service door outline
    o.append(lathe("band_b", [(0.0, 0.31), (0.565, 0.31), (0.565, 0.345), (0.0, 0.345)], CI, 64))
    o.append(lathe("band_t", [(0.0, 2.83), (0.565, 2.83), (0.565, 2.86), (0.0, 2.86)], CI, 64))
    finish("ad_column", o, author=AUTHOR,
           notes="Morris-type advertising column: granite step, cast-iron base moulding, poster drum (Paper_Posters: "
                 "generated abstract colour-block posters, no text), cornice, ribbed dome, finial. Rotationally "
                 "symmetric; no preferred front", tri_budget=60000)


# ------------------------------------------------------------------------------------------------ 8 pa_tower
def build_pa_tower():
    reset()
    gc, gn = gen_grille("pa_grille")
    CAB = mat("Plywood_Cabinet", (0.022, 0.022, 0.024), 0.88, tex=dict(normal_dx=TEX + "/plywood/plywood_nor_dx_2k.jpg"),
              uv_scale=1.0)
    GR = mat("Steel_Grille", (1, 1, 1), 0.45, 0.75, tex=dict(color=gc, normal=gn), uv_scale=9.0)
    PO = mat("Steel_Pole", (0.04, 0.04, 0.045), 0.35, 0.9)
    PL = mat("Plastic_Trim", (0.03, 0.03, 0.032), 0.55)
    LD = mat("Light_PowerLED", (0.1, 0.3, 1.0), 0.3, emission=(0.2, 0.45, 1.0), emit_strength=8.0)
    AL = mat("Alumin_AmpPlate", (0.55, 0.56, 0.58), 0.4, 1.0)
    o = []
    # subwoofer cabinet on the floor (front grille -y)
    W, D, H = 0.7, 0.62, 0.62
    o.append(box("sub", -W / 2, W / 2, -D / 2, D / 2, 0.025, 0.025 + H, CAB, 0.012, 3))
    o.append(box("subgr", -W / 2 + 0.03, W / 2 - 0.03, -D / 2 - 0.006, -D / 2 + 0.01, 0.055, H - 0.005, GR, 0.003, 1))
    for sx in (-1, 1):
        for sy in (-1, 1):
            for sz in (0, 1):
                z = 0.025 + sz * H
                o.append(box("corner", sx * W / 2 - 0.035, sx * W / 2 + 0.035, sy * D / 2 - 0.035, sy * D / 2 + 0.035,
                             z - 0.035, z + 0.035, PL, 0.012, 3))
            o.append(cyl("foot", (sx * (W / 2 - 0.07), sy * (D / 2 - 0.07), 0.0), (sx * (W / 2 - 0.07), sy * (D / 2 - 0.07), 0.025),
                         0.03, PL, verts=12))
    for sx in (-1, 1):   # recessed side handles
        o.append(box("handle", sx * W / 2 - 0.006, sx * W / 2 + 0.006, -0.1, 0.1, 0.42, 0.47, PL, 0.004, 1))
    # amp plate on the back (+y)
    o.append(box("amp", -0.2, 0.2, D / 2 - 0.004, D / 2 + 0.008, 0.18, 0.5, AL, 0.004, 1))
    for i in range(4):
        o.append(cyl("knob", (-0.14 + i * 0.07, D / 2 + 0.008, 0.44), (-0.14 + i * 0.07, D / 2 + 0.026, 0.44), 0.013, PL, verts=12))
    for i in range(2):
        o.append(cyl("jack", (-0.1 + i * 0.12, D / 2 + 0.008, 0.28), (-0.1 + i * 0.12, D / 2 + 0.02, 0.28), 0.018, PL, verts=12))
    o.append(box("led", 0.14, 0.155, D / 2 + 0.008, D / 2 + 0.012, 0.36, 0.37, LD, 0.001, 1))
    o.append(box("led2", 0.0, 0.035, -D / 2 - 0.008, -D / 2 - 0.004, 0.04, 0.046, LD, 0.001, 1))
    # pole socket + 2-part speaker pole with clamp
    zt = 0.025 + H
    o.append(cyl("socket", (0, 0, zt), (0, 0, zt + 0.05), 0.035, PL, verts=16))
    o.append(cyl("pole_lo", (0, 0, zt + 0.05), (0, 0, 1.36), 0.019, PO, verts=16))
    o.append(cyl("clamp", (0, 0, 1.32), (0, 0, 1.38), 0.027, PL, verts=16))
    o.append(rod("knobshaft", (0.0, -0.025, 1.35), (0.0, -0.06, 1.35), 0.006, PO, 8))
    o.append(box("knob_t", -0.035, 0.035, -0.072, -0.058, 1.34, 1.36, PL, 0.004, 1))
    o.append(cyl("pole_up", (0, 0, 1.36), (0, 0, 1.9), 0.0165, PO, verts=16))
    # full-range top cabinet (trapezoid in plan, wider at the front)
    zb, zt2 = 1.86, 2.58
    poly = [(-0.23, -0.2), (0.23, -0.2), (0.16, 0.19), (-0.16, 0.19)]
    o.append(extrude_xy("top", poly, zb, zt2, CAB, 0.012, 3))
    o.append(box("topgr", -0.21, 0.21, -0.206, -0.19, zb + 0.025, zt2 - 0.025, GR, 0.003, 1))
    o.append(cyl("topsock", (0, 0, zb - 0.002), (0, 0, zb + 0.02), 0.04, PL, verts=16))
    o.append(box("tophandle", -0.09, 0.09, -0.03, 0.03, zt2 - 0.004, zt2 + 0.012, PL, 0.005, 1))
    for (x, y) in poly:
        for z in (zb, zt2):
            o.append(box("tcorner", x - 0.03, x + 0.03, y - 0.03, y + 0.03, z - 0.03, z + 0.03, PL, 0.01, 2))
    o.append(box("topled", 0.0, 0.03, -0.212, -0.207, zb + 0.008, zb + 0.014, LD, 0.001, 1))
    # speaker cable from the top down the pole into the sub
    o.append(ptube("cable", [(0.12, 0.19, 2.0), (0.06, 0.06, 1.9), (0.022, 0.02, 1.75), (0.022, 0.02, 0.75),
                             (0.08, 0.2, 0.66), (0.1, 0.33, 0.45), (0.1, 0.33, 0.32)], 0.006, PL, 8))
    finish("pa_tower", o, author=AUTHOR,
           notes="PA stack: ground subwoofer (grille -y, amp panel +y) + 35 mm speaker pole with clamp + trapezoid "
                 "full-range top cabinet; perforated grilles are a generated texture (no geometry holes)",
           tri_budget=60000)


# ------------------------------------------------------------------------------------------------ 9 stage
def build_stage():
    reset()
    H = 1.2
    PLY = mat("Plywood_Deck", (0.5, 0.4, 0.3), 0.6, tex="plywood", tint=(0.75, 0.7, 0.65), uv_scale=0.5)
    AL = mat("Alumin_DeckFrame", (0.78, 0.79, 0.8), 0.32, 1.0)
    ST = mat("Steel_Scaffold", (0.62, 0.63, 0.64), 0.4, 1.0, tex="Metal032", uv_scale=1.0)
    FAB = mat("Fabric_Skirt", (0.012, 0.012, 0.013), 0.92, tex=LINEN, uv_scale=3.0)
    TAPE = mat("Plastic_Tape", (0.85, 0.85, 0.82), 0.55)
    o = []
    for x0 in (-4, -2, 0, 2):
        for y0 in (-2, -1, 0, 1):
            deck_module(o, x0, x0 + 2, y0, y0 + 1, H, PLY, AL)
    xs = (-3.94, -2.0, 0.0, 2.0, 3.94); ys = (-1.94, -1.0, 0.0, 1.0, 1.94)
    deck_legs(o, xs, ys, H, ST)
    # bracing: along the back row and the side rows (diagonals + horizontal ledgers)
    for a, b in zip(xs, xs[1:]):
        for y in (1.94, -1.94):
            o.append(rod("ledger", (a, y, 0.25), (b, y, 0.25), 0.02, ST, 8))
            o.append(rod("diag", (a, y, 0.25), (b, y, H - 0.18), 0.02, ST, 8))
    for a, b in zip(ys, ys[1:]):
        for x in (-3.94, 3.94):
            o.append(rod("ledger", (x, a, 0.25), (x, b, 0.25), 0.02, ST, 8))
            o.append(rod("diag", (x, b, 0.25), (x, a, H - 0.18), 0.02, ST, 8))
    zt, zb = H - 0.006, 0.015
    o.append(skirt("sk_f", (-4, -2), (4, -2), (0, -1), zt, zb, FAB))
    o.append(skirt("sk_l", (-4, 2), (-4, -2), (-1, 0), zt, zb, FAB))
    o.append(skirt("sk_r", (4, -2), (4, 2), (1, 0), zt, zb, FAB))
    # side stair on the stage-left end (-x): build along y, rotate so it rises toward +x
    st = []
    stair_unit(st, -0.6, 0.6, -1.15, 0.0, H, 6, PLY, FAB, TAPE, AL)
    T = Matrix.Translation((-4.0, -1.0, 0)) @ Matrix.Rotation(R(-90), 4, "Z")
    bpy.context.view_layer.update()
    for ob in st:
        ob.matrix_world = T @ ob.matrix_world
    o += st
    # white edge-marking tape along the front edge + centre mark
    o.append(box("edge", -3.98, 3.98, -1.985, -1.94, H, H + 0.0015, TAPE, 0.0005, 1))
    o.append(box("cm1", -0.02, 0.02, -1.9, -1.6, H, H + 0.0015, TAPE, 0.0005, 1))
    finish("stage", o, author=AUTHOR,
           notes="8x4 m stage: 16 deck modules (plywood on aluminium frames) at 1.20 m on scaffold legs with braces, "
                 "black pleated skirt on front (-y, audience) + sides, back open; stair (6 x 0.2 m risers, aluminium "
                 "stringers, no handrail) on the -x end, so the bounds are 9.15 m long and the deck centre sits at x=+0.575 from the pivot",
           tri_budget=60000)


# ------------------------------------------------------------------------------------------------ 10 cafe_set
def gen_weave(name, res=512, n=8):
    yy, xx = np.mgrid[0:res, 0:res] / res * n
    cx, cy = np.floor(xx), np.floor(yy)
    fx, fy = xx % 1.0, yy % 1.0
    over = ((cx + cy) % 2 == 0)
    # strand profile across its width
    px = np.sin(np.pi * fx) ** 0.6; py = np.sin(np.pi * fy) ** 0.6
    hgt = np.where(over, py * (0.6 + 0.4 * np.sin(np.pi * fx)), px * (0.6 + 0.4 * np.sin(np.pi * fy)))
    ca = np.array([0.78, 0.72, 0.6], np.float32); cb = np.array([0.08, 0.13, 0.25], np.float32)
    col = np.where(over[..., None], ca, cb) * (0.55 + 0.45 * hgt[..., None])
    return save_img(name + "_col", col.astype(np.float32)), save_img(name + "_nrm", height_to_normal(hgt, 3.0).astype(np.float32))


def bistro_chair(o, FR, WV, RB, tm):
    parts = []
    sw, sd, zs = 0.42, 0.42, 0.46
    # seat (woven) + frame ring
    parts.append(box("seat", -sw / 2 + 0.01, sw / 2 - 0.01, -sd / 2 + 0.01, sd / 2 - 0.01, zs - 0.012, zs + 0.008, WV, 0.012, 2))
    ring = [(-sw / 2, -sd / 2, zs), (sw / 2, -sd / 2, zs), (sw / 2, sd / 2, zs), (-sw / 2, sd / 2, zs), (-sw / 2, -sd / 2, zs),
            (sw / 2, -sd / 2, zs)]
    bm = bmesh.new()
    # rounded ring: fillet corners
    P = []
    for i in range(1, 5):
        a, b, c = Vector(ring[i - 1]), Vector(ring[i]), Vector(ring[i + 1])
        for k in range(5):
            t = k / 4
            s0 = b + (a - b).normalized() * 0.05; e0 = b + (c - b).normalized() * 0.05
            P.append((1 - t) ** 2 * s0 + 2 * (1 - t) * t * b + t ** 2 * e0)
    P.append(P[0])
    ptube_bm(bm, P, 0.012, 8, caps=False)
    # legs: front straight with slight splay; back legs continue up into the backrest
    for sx in (-1, 1):
        ptube_bm(bm, [(sx * 0.2, -0.2, 0.012), (sx * 0.19, -0.18, zs)], 0.012, 8)
        ptube_bm(bm, [(sx * 0.2, 0.24, 0.012), (sx * 0.19, 0.19, zs), (sx * 0.19, 0.22, 0.62), (sx * 0.2, 0.27, 0.86)], 0.012, 8)
    # stretcher ring
    ptube_bm(bm, [(-0.2, -0.19, 0.22), (0.2, -0.19, 0.22), (0.2, 0.21, 0.22), (-0.2, 0.21, 0.22), (-0.2, -0.19, 0.22)], 0.008, 6)
    # back top rail (arc)
    arc = [(0.2 * math.sin(a), 0.27 + 0.05 * math.cos(a) - 0.05 + 0.0, 0.86) for a in np.linspace(-math.pi / 2, math.pi / 2, 9)]
    arc = [(x, 0.27 + 0.05 * (1 - (x / 0.2) ** 2), z) for (x, y, z) in arc]
    ptube_bm(bm, arc, 0.013, 8)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    parts.append(mk("frame", bm, FR))
    # woven backrest panel following the arc, leaning back
    def back(u, v):
        x = -0.19 + 0.38 * u
        z = 0.62 + 0.22 * v
        y = 0.22 + 0.05 * v / 1.0 + 0.05 * (1 - (x / 0.2) ** 2) * v + 0.02
        return (x, y, z)
    bp = canvas_grid("back", 10, 3, back, lambda i: 0)
    bp.data.materials.append(WV)
    so = bp.modifiers.new("solid", "SOLIDIFY"); so.thickness = 0.012; so.offset = 0
    _sharp(bp, 60); parts.append(bp)
    for sx in (-1, 1):
        for yy in (-0.2, 0.24):
            parts.append(cyl("glide", (sx * 0.2, yy, 0.0), (sx * 0.2, yy, 0.014), 0.014, RB, verts=10))
    bpy.context.view_layer.update()
    for p_ in parts:
        p_.matrix_world = tm @ p_.matrix_world
    o += parts


def build_cafe_set():
    reset()
    wc, wn = gen_weave("cafe_weave")
    CI = mat("Steel_CastIron", (0.02, 0.02, 0.022), 0.45, 0.6)
    TP = mat("Stone_TableTop", (0.8, 0.79, 0.76), 0.22)
    RM = mat("Alumin_Rim", (0.7, 0.71, 0.72), 0.3, 1.0)
    FR = mat("Wood_RattanFrame", (0.32, 0.19, 0.09), 0.45)
    WV = mat("Plastic_Weave", (1, 1, 1), 0.5, tex=dict(color=wc, normal=wn), uv_scale=14.0)
    RB = mat("Rubber_Glides", (0.02, 0.02, 0.02), 0.85)
    o = []
    # round bistro table: top dia 0.6 with aluminium rim, moulded cast-iron column, 4 curved feet
    o.append(cyl("top", (0, 0, 0.715), (0, 0, 0.738), 0.296, TP, verts=48))
    o.append(lathe("rim", [(0.0, 0.708), (0.3, 0.708), (0.302, 0.712), (0.302, 0.736), (0.298, 0.74), (0.294, 0.74),
                           (0.294, 0.71), (0.0, 0.71)], RM, 48))
    o.append(lathe("column", [(0.0, 0.06), (0.06, 0.06), (0.06, 0.09), (0.035, 0.12), (0.025, 0.2), (0.032, 0.24),
                              (0.022, 0.28), (0.02, 0.6), (0.03, 0.63), (0.024, 0.66), (0.08, 0.69), (0.1, 0.708),
                              (0.0, 0.708)], CI, 24))
    bm = bmesh.new()
    for k in range(4):
        a = math.pi / 4 + k * math.pi / 2
        c, s_ = math.cos(a), math.sin(a)
        pts = [(0.04 * c, 0.04 * s_, 0.09), (0.12 * c, 0.12 * s_, 0.06), (0.2 * c, 0.2 * s_, 0.03), (0.26 * c, 0.26 * s_, 0.02),
               (0.3 * c, 0.3 * s_, 0.025)]
        ptube_bm(bm, pts, 0.016, 8)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    o.append(mk("feet", bm, CI))
    for k in range(4):
        a = math.pi / 4 + k * math.pi / 2
        o.append(cyl("tglide", (0.29 * math.cos(a), 0.29 * math.sin(a), 0.0), (0.29 * math.cos(a), 0.29 * math.sin(a), 0.012),
                     0.018, RB, verts=10))
    # two chairs diagonally opposite, facing the table (slightly casual angles)
    for (cx, cy, rz) in ((-0.46, -0.44, 135 + 7), (0.47, 0.45, -45 - 5)):
        bistro_chair(o, FR, WV, RB, Matrix.Translation((cx, cy, 0)) @ Matrix.Rotation(R(rz), 4, "Z"))
    finish("cafe_set", o, author=AUTHOR,
           notes="round bistro table (dia 0.6, cast-iron base, stone top with aluminium rim) + 2 rattan-frame bistro "
                 "chairs with woven seats/backs (generated weave texture), chairs on the diagonal facing the table",
           tri_budget=60000)


# ------------------------------------------------------------------------------------------------ 11 parasol
def build_parasol():
    reset()
    FAB = mat("Fabric_Canopy", (0.72, 0.66, 0.54), 0.85, tex=LINEN, uv_scale=3.0)
    AL = mat("Alumin_Pole", (0.75, 0.76, 0.77), 0.3, 1.0)
    CO = mat("Concrete_Base", (0.5, 0.5, 0.48), 0.8, tex="concrete_wall_008", uv_scale=1.0)
    PL = mat("Plastic_Fittings", (0.03, 0.03, 0.032), 0.5)
    o = []
    Rr, ztop, zedge = 1.3, 2.3, 2.0
    # base: concrete slab with steel socket and tightening knob
    o.append(box("slab", -0.25, 0.25, -0.25, 0.25, 0.0, 0.08, CO, 0.012, 3))
    o.append(cyl("socket", (0, 0, 0.08), (0, 0, 0.32), 0.03, PL, verts=16))
    o.append(rod("tknob", (0.03, 0, 0.27), (0.07, 0, 0.27), 0.007, PL, 8))
    o.append(cyl("tknob2", (0.07, 0, 0.255), (0.07, 0, 0.285), 0.016, PL, verts=10))
    o.append(cyl("pole", (0, 0, 0.1), (0, 0, ztop + 0.02), 0.019, AL, verts=16))
    o.append(cyl("sleeve", (0, 0, 1.1), (0, 0, 1.18), 0.023, PL, verts=16))
    zr = 1.66
    o.append(cyl("runner", (0, 0, zr - 0.06), (0, 0, zr + 0.06), 0.034, PL, verts=16))
    o.append(cyl("hub", (0, 0, ztop - 0.07), (0, 0, ztop - 0.01), 0.036, PL, verts=16))
    o.append(rod("pin", (-0.03, 0, zr - 0.12), (0.03, 0, zr - 0.12), 0.004, AL, 6))
    def zprof(r):
        return ztop - (ztop - zedge) * (r / Rr) ** 1.5
    # canopy: 8 panels with straight edges between ribs and a slight sag
    nseg, nr = 8, 12
    bm = bmesh.new()
    rows = []
    for j in range(1, nr + 1):
        rr = Rr * j / nr
        row = []
        for k in range(8 * nseg):
            ph = 2 * math.pi * k / (8 * nseg)
            loc = (ph % (math.pi / 4)) - math.pi / 8
            rp = rr * math.cos(math.pi / 8) / math.cos(loc)
            fr = (ph % (math.pi / 4)) / (math.pi / 4)
            z = zprof(rp) - 0.035 * math.sin(math.pi * fr) * (rr / Rr)
            row.append(bm.verts.new((rp * math.cos(ph), rp * math.sin(ph), z)))
        rows.append(row)
    c = bm.verts.new((0, 0, ztop + 0.005))
    n = 8 * nseg
    for k in range(n):
        bm.faces.new((c, rows[0][k], rows[0][(k + 1) % n]))
    for j in range(nr - 1):
        for k in range(n):
            bm.faces.new((rows[j][k], rows[j + 1][k], rows[j + 1][(k + 1) % n], rows[j][(k + 1) % n]))
    # valance flaps hanging 0.13 m from the edge
    edge = rows[-1]
    low = []
    for k in range(n):
        v = edge[k].co
        fr = (k % nseg) / nseg
        low.append(bm.verts.new((v.x * 1.004, v.y * 1.004, v.z - 0.11 - 0.025 * math.sin(math.pi * fr))))
    for k in range(n):
        if k % nseg == nseg - 1:
            pass
        bm.faces.new((edge[k], edge[(k + 1) % n], low[(k + 1) % n], low[k]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    can = mk("canopy", bm, FAB); _sharp(can, 70)
    so = can.modifiers.new("solid", "SOLIDIFY"); so.thickness = 0.004; so.offset = 1
    o.append(can)
    # ribs + stretchers + tips
    bm = bmesh.new()
    for k in range(8):
        ph = 2 * math.pi * k / 8
        cph, sph = math.cos(ph), math.sin(ph)
        pts = [((0.04 + (Rr - 0.04) * t) * cph, (0.04 + (Rr - 0.04) * t) * sph, zprof(0.04 + (Rr - 0.04) * t) - 0.014)
               for t in np.linspace(0, 1, 8)]
        ptube_bm(bm, pts, 0.008, 6)
        rs = 0.62
        ptube_bm(bm, [(0.036 * cph, 0.036 * sph, zr + 0.03), (rs * cph, rs * sph, zprof(rs) - 0.022)], 0.006, 6)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    o.append(mk("ribs", bm, AL))
    for k in range(8):
        ph = 2 * math.pi * k / 8
        p_ = Vector((Rr * math.cos(ph), Rr * math.sin(ph), zprof(Rr) - 0.012))
        o.append(cyl("tip", tuple(p_ - p_.normalized() * 0.0), tuple(p_ + Vector((p_.x, p_.y, 0)).normalized() * 0.03),
                     0.01, PL, verts=8))
    # vent cap + finial
    o.append(lathe("vent", [(0.0, ztop + 0.08), (0.24, ztop + 0.02), (0.25, ztop + 0.005), (0.235, ztop + 0.01),
                            (0.0, ztop + 0.065)], FAB, 32))
    o.append(cyl("ventpost", (0, 0, ztop), (0, 0, ztop + 0.07), 0.02, PL, verts=12))
    o.append(lathe("finial", [(0.0, ztop + 0.075), (0.03, ztop + 0.09), (0.04, ztop + 0.13), (0.03, ztop + 0.17),
                              (0.0, ztop + 0.19)], PL, 16))
    finish("parasol", o, author=AUTHOR,
           notes="cafe parasol: concrete base slab + socket, 38 mm aluminium pole, 8-rib canopy (ecru fabric, dia 2.6 "
                 "across ribs) with valance flaps, runner + stretchers, vent cap and finial. Rotationally symmetric",
           tri_budget=60000)


# ------------------------------------------------------------------------------------------------ 12 memorial
def build_memorial():
    reset()
    GR = mat("Stone_Granite", (0.3, 0.3, 0.3), 0.55, tex="granite_tile", uv_scale=0.45)
    SS = mat("Stone_Sandstone", (0.6, 0.55, 0.45), 0.8, tex="sandstone_blocks_04", uv_scale=0.35)
    BR = mat("Steel_Bronze", (0.28, 0.2, 0.1), 0.42, 1.0)
    o = []
    # three granite steps
    for (hw, z0, z1) in ((1.2, 0.0, 0.24), (1.0, 0.24, 0.48), (0.8, 0.48, 0.72)):
        o.append(box("step", -hw, hw, -hw, hw, z0, z1, GR, 0.015, 2))
    # sandstone pedestal: base moulding, die, cornice
    o.append(box("plinth", -0.66, 0.66, -0.66, 0.66, 0.72, 0.84, SS, 0.012, 2))
    o.append(box("plinth2", -0.61, 0.61, -0.61, 0.61, 0.84, 0.92, SS, 0.02, 3))
    o.append(box("die", -0.55, 0.55, -0.55, 0.55, 0.92, 2.15, SS, 0.01, 2))
    o.append(box("corn1", -0.6, 0.6, -0.6, 0.6, 2.15, 2.22, SS, 0.02, 3))
    o.append(box("corn2", -0.66, 0.66, -0.66, 0.66, 2.22, 2.32, SS, 0.012, 2))
    o.append(box("corn3", -0.6, 0.6, -0.6, 0.6, 2.32, 2.4, SS, 0.01, 2))
    # panel mouldings on the four die faces + bronze plaque with an illegible inscription band on the front (-y)
    for rz in (0, 90, 180, 270):
        parts = []
        parts.append(box("pf_t", -0.4, 0.4, -0.565, -0.55, 1.98, 2.02, SS, 0.004, 1))
        parts.append(box("pf_b", -0.4, 0.4, -0.565, -0.55, 1.05, 1.09, SS, 0.004, 1))
        parts.append(box("pf_l", -0.4, -0.36, -0.565, -0.55, 1.05, 2.02, SS, 0.004, 1))
        parts.append(box("pf_r", 0.36, 0.4, -0.565, -0.55, 1.05, 2.02, SS, 0.004, 1))
        if rz == 0:
            parts.append(box("plaque", -0.3, 0.3, -0.575, -0.55, 1.25, 1.8, BR, 0.006, 2))
            parts.append(box("plq_rim", -0.28, 0.28, -0.582, -0.57, 1.77, 1.78, BR, 0.002, 1))
            parts.append(box("plq_rim2", -0.28, 0.28, -0.582, -0.57, 1.27, 1.28, BR, 0.002, 1))
            for i, w in enumerate((0.36, 0.44, 0.3, 0.4, 0.34, 0.22)):
                z = 1.68 - i * 0.065
                parts.append(box("line", -w / 2, w / 2, -0.58, -0.572, z, z + 0.018, BR, 0.002, 1))
        bpy.context.view_layer.update()
        for p_ in parts:
            p_.matrix_world = Matrix.Rotation(R(rz), 4, "Z") @ p_.matrix_world
        o += parts
    # bronze wreath leaning on the front step
    bm = bmesh.new()
    pts = [(0.22 * math.cos(a), 0.0, 0.22 * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 33)]
    ptube_bm(bm, pts, 0.035, 8, caps=False)
    for k in range(24):
        a = 2 * math.pi * k / 24
        c = Vector((0.22 * math.cos(a), 0.0, 0.22 * math.sin(a)))
        t = Vector((-math.sin(a), 0, math.cos(a)))
        for side in (-1, 1):
            q0 = c + Vector((0.22 * math.cos(a), 0, 0.22 * math.sin(a))).normalized() * 0.03 * side
            ptube_bm(bm, [tuple(q0), tuple(q0 + t * 0.05 + Vector((0, -0.012, 0)))], 0.012, 5)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    wr = mk("wreath", bm, BR)
    wr.matrix_world = Matrix.Translation((0.0, -0.74, 0.72 + 0.255)) @ Matrix.Rotation(R(-12), 4, "X")
    o.append(wr)
    # obelisk: shaft base block, tapered shaft, pyramidion
    o.append(box("sbase", -0.45, 0.45, -0.45, 0.45, 2.4, 2.72, SS, 0.012, 2))
    o.append(box("sbase2", -0.4, 0.4, -0.4, 0.4, 2.72, 2.78, SS, 0.012, 2))
    bm = bmesh.new()
    b0, b1, zb, zt = 0.36, 0.23, 2.78, 6.15
    lo = [bm.verts.new((sx * b0, sy * b0, zb)) for sx, sy in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    hi = [bm.verts.new((sx * b1, sy * b1, zt)) for sx, sy in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    ap = bm.verts.new((0, 0, 6.5))
    bm.faces.new(list(reversed(lo)))
    for i in range(4):
        j = (i + 1) % 4
        bm.faces.new((lo[i], lo[j], hi[j], hi[i]))
        bm.faces.new((hi[i], hi[j], ap))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    sh = mk("shaft", bm, SS); bevel(sh, 0.012, 2, angle=20)
    o.append(sh)
    # carved band (shallow raised fillet) near the shaft foot
    o.append(box("band", -0.37, 0.37, -0.37, 0.37, 3.05, 3.09, SS, 0.006, 1))
    finish("memorial", o, author=AUTHOR,
           notes="memorial: 3 granite steps, sandstone pedestal with panel mouldings, blank bronze plaque with an "
                 "illegible raised line band on the front (-y), bronze wreath on the front step, sandstone obelisk "
                 "with pyramidion. No names / real text", tri_budget=60000)


# ------------------------------------------------------------------------------------------------ 13 floodlight_mast
def build_floodlight_mast():
    reset()
    GV = mat("Steel_Galv", (0.62, 0.63, 0.64), 0.38, 1.0, tex="Metal032", uv_scale=0.8)
    CO = mat("Concrete_Foundation", (0.5, 0.5, 0.48), 0.85, tex="Concrete031", uv_scale=1.0)
    HS = mat("Steel_FloodHousing", (0.09, 0.095, 0.1), 0.45, 0.7)
    LN = mat("Light_FloodLens", (0.55, 0.58, 0.6), 0.04, 0.0, emission=(1.0, 0.95, 0.85), emit_strength=1.2)
    o = []
    o.append(box("found", -0.4, 0.4, -0.4, 0.4, 0.0, 0.25, CO, 0.02, 3))
    o.append(cyl("flange", (0, 0, 0.25), (0, 0, 0.275), 0.3, GV, verts=32))
    for k in range(8):
        a = 2 * math.pi * k / 8 + math.pi / 8
        x, y = 0.25 * math.cos(a), 0.25 * math.sin(a)
        o.append(cyl("nut", (x, y, 0.275), (x, y, 0.3), 0.022, GV, verts=6))
        o.append(cyl("bolt", (x, y, 0.3), (x, y, 0.33), 0.013, GV, verts=8))
    # tapered 12-sided mast
    o.append(cyl("mast", (0, 0, 0.27), (0, 0, 14.55), 0.165, GV, r1=0.075, verts=16))
    o.append(cyl("cap", (0, 0, 14.55), (0, 0, 14.6), 0.085, GV, verts=16))
    o.append(rod("finial", (0, 0, 14.6), (0, 0, 15.0), 0.01, GV, 8))
    # inspection door near the base (front -y)
    o.append(box("door", -0.07, 0.07, -0.168, -0.155, 0.7, 1.2, GV, 0.006, 2))
    o.append(box("lock", -0.012, 0.012, -0.175, -0.165, 0.94, 0.96, HS, 0.002, 1))
    # ladder on the back (+y): rails + rungs + standoffs, from 2.4 m up
    yl = 0.33
    bm = bmesh.new()
    for sx in (-1, 1):
        ptube_bm(bm, [(sx * 0.2, yl, 2.4), (sx * 0.2, yl, 14.3)], 0.016, 6)
    z = 2.55
    while z < 14.2:
        ptube_bm(bm, [(-0.2, yl, z), (0.2, yl, z)], 0.011, 6)
        z += 0.3
    for zz in np.arange(2.6, 14.3, 1.8):
        rad = 0.165 + (0.075 - 0.165) * (zz - 0.27) / (14.55 - 0.27)
        for sx in (-1, 1):
            ptube_bm(bm, [(sx * 0.05, rad * 0.8, zz), (sx * 0.2, yl, zz)], 0.012, 6)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    o.append(mk("ladder", bm, GV))
    # headframe: two horizontal channels in front of the mast top, clamped to the mast
    for zz in (14.15, 14.7):
        o.append(box("hbar", -0.78, 0.78, -0.21, -0.13, zz - 0.04, zz + 0.04, GV, 0.006, 2))
        o.append(box("hclamp", -0.1, 0.1, -0.13, 0.1, zz - 0.06, zz + 0.06, GV, 0.008, 2))
    for sx in (-1, 1):
        o.append(box("hpost", sx * 0.78 - 0.04, sx * 0.78 + 0.04, -0.21, -0.13, 14.11, 14.74, GV, 0.006, 2))
    # 6 flood heads (2 rows x 3), aimed -y, tilted 20 deg down
    def head(cx, cz, tilt):
        parts = []
        parts.append(box("hsg", -0.22, 0.22, -0.06, 0.06, -0.17, 0.17, HS, 0.015, 2))
        parts.append(box("bezel", -0.215, 0.215, -0.075, -0.06, -0.165, 0.165, HS, 0.01, 2))
        parts.append(box("lens", -0.19, 0.19, -0.078, -0.07, -0.14, 0.14, LN, 0.003, 1))
        for i in range(7):
            x = -0.18 + i * 0.06
            parts.append(box("fin", x - 0.005, x + 0.005, 0.06, 0.11, -0.15, 0.15, HS, 0.002, 1))
        for sx in (-1, 1):
            parts.append(box("yoke", sx * 0.235 - 0.008, sx * 0.235 + 0.008, -0.03, 0.03, -0.05, 0.05, GV, 0.003, 1))
        parts.append(box("yokeb", -0.245, 0.245, 0.11, 0.15, -0.03, 0.03, GV, 0.004, 1))
        bpy.context.view_layer.update()
        tm = Matrix.Translation((cx, -0.36, cz)) @ Matrix.Rotation(R(tilt), 4, "X")
        for p_ in parts:
            p_.matrix_world = tm @ p_.matrix_world
        # arm from the yoke to the channel
        parts.append(box("arm", cx - 0.03, cx + 0.03, -0.25, -0.15, cz - 0.03 + 0.04, cz + 0.03 + 0.04, GV, 0.004, 1))
        return parts
    for (cx, cz) in ((-0.5, 14.15), (0.0, 14.15), (0.5, 14.15), (-0.5, 14.7), (0.0, 14.7), (0.5, 14.7)):
        o += head(cx, cz, 20)
    # junction box on the mast below the headframe
    o.append(box("jbox", -0.1, 0.1, -0.2, -0.1, 13.6, 13.85, HS, 0.01, 2))
    finish("floodlight_mast", o, author=AUTHOR,
           notes="15 m tapered galvanised tubular mast on a concrete footing (flange + anchor bolts), inspection door "
                 "(-y), climbing ladder on +y from 2.4 m, headframe with 6 flood heads (2x3) aimed -y and tilted 20 deg "
                 "down (Light_FloodLens), junction box; textures capped at 1024 px", tri_budget=60000, max_tex=1024)


# ------------------------------------------------------------------------------------------------ 14 fence_panel
def build_fence_panel():
    reset()
    GN = mat("Steel_PowderGreen", (0.018, 0.06, 0.035), 0.42, 0.35)
    CL = mat("Steel_Clamp", (0.6, 0.61, 0.62), 0.35, 1.0)
    PC = mat("Plastic_PostCap", (0.015, 0.015, 0.015), 0.5)
    o = []
    xp = 1.47                                   # post centre (right end)
    xa, xb = -1.5, xp - 0.035                   # panel wire extent
    z0, z1 = 0.05, 2.33
    bends = (0.42, 1.2, 1.98)
    dep = 0.04
    def yz(z):
        for zb in bends:
            if abs(z - zb) < 0.1:
                return dep * (1 - abs(z - zb) / 0.1)
        return 0.0
    bm = bmesh.new()
    nv = int(round((xb - xa) / 0.05))
    for i in range(nv + 1):
        x = xa + 0.012 + i * (xb - xa - 0.024) / nv
        zs = [z0 - 0.0]
        for zb in bends:
            zs += [zb - 0.1, zb, zb + 0.1]
        zs += [z1 + 0.03]
        ptube_bm(bm, [(x, yz(z), z) for z in zs], 0.0026, 6)
    hz = [0.08 + 0.2 * k for k in range(12)] + [z1]
    for zh in hz:
        ptube_bm(bm, [(xa, yz(zh) - 0.0052, zh), (xb + 0.01, yz(zh) - 0.0052, zh)], 0.0026, 6)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    o.append(mk("mesh", bm, GN))
    # 60x60 post with cap, 4 clamps
    o.append(box("post", xp - 0.03, xp + 0.03, -0.036, 0.044, 0.0, 2.38, GN, 0.004, 2))
    o.append(box("cap", xp - 0.033, xp + 0.033, -0.039, 0.047, 2.38, 2.4, PC, 0.006, 2))
    for zc in (0.3, 0.9, 1.5, 2.1):
        o.append(box("clamp", xp - 0.042, xp + 0.042, -0.044, 0.052, zc - 0.03, zc + 0.03, CL, 0.004, 2))
        o.append(box("clampt", xp - 0.08, xp - 0.035, -0.016, -0.004, zc - 0.025, zc + 0.025, CL, 0.002, 1))
        o.append(rod("bolt", (xp - 0.06, -0.028, zc), (xp - 0.06, 0.002, zc), 0.005, CL, 8))
        o.append(cyl("bhead", (xp - 0.06, -0.03, zc), (xp - 0.06, -0.022, zc), 0.009, CL, verts=8))
    finish("fence_panel", o, author=AUTHOR,
           notes="security fence panel: 200x50 mm welded mesh (5 mm wires as real geometry, 3 V-folds, 30 mm top "
                 "spikes), RAL 6005 green powder coat; 60x80 post at the +x end with cap and 4 galvanised clamps; "
                 "the -x end has no post (tile panels with a 2.94 m pitch so the next panel's post closes it)",
           tri_budget=60000)


# ------------------------------------------------------------------------------------------------ 15 gate_barrier
def build_gate_barrier():
    reset()
    CB = mat("Steel_Cabinet", (0.75, 0.22, 0.02), 0.42, 0.3)
    WB = mat("Alumin_BoomWhite", (0.85, 0.86, 0.86), 0.3, 0.6)
    RD = mat("Plastic_BoomRed", (0.6, 0.02, 0.02), 0.4)
    RB = mat("Rubber_Bumper", (0.015, 0.015, 0.015), 0.85)
    LD = mat("Light_BoomLED", (0.6, 0.05, 0.03), 0.3, emission=(1.0, 0.08, 0.04), emit_strength=6.0)
    BC = mat("Light_Beacon", (0.9, 0.5, 0.05), 0.2, emission=(1.0, 0.55, 0.05), emit_strength=3.0)
    o = []
    x0, x1, y0, y1 = -2.5, -2.16, -0.15, 0.2
    o.append(box("plate", x0 - 0.06, x1 + 0.06, y0 - 0.07, y1 + 0.07, 0.0, 0.012, CB, 0.003, 1))
    for sx in (x0 - 0.03, x1 + 0.03):
        for sy in (y0 - 0.04, y1 + 0.04):
            o.append(cyl("nut", (sx, sy, 0.012), (sx, sy, 0.03), 0.012, CB, verts=6))
    o.append(box("cab", x0, x1, y0, y1, 0.012, 1.0, CB, 0.012, 3))
    o.append(box("capb", x0 - 0.015, x1 + 0.015, y0 - 0.015, y1 + 0.015, 1.0, 1.04, CB, 0.015, 3))
    # door outline on the back (+y) + lock, vent slots on the -x end
    for (a, b, c, d) in ((x0 + 0.03, x1 - 0.03, 0.08, 0.085), (x0 + 0.03, x1 - 0.03, 0.9, 0.905),
                         (x0 + 0.03, x0 + 0.035, 0.08, 0.905), (x1 - 0.035, x1 - 0.03, 0.08, 0.905)):
        o.append(box("door", a, b, y1 - 0.002, y1 + 0.002, c, d, RB, 0.0, 1))
    o.append(cyl("lock", (x1 - 0.07, y1, 0.75), (x1 - 0.07, y1 + 0.012, 0.75), 0.012, WB, verts=12))
    for k in range(5):
        z = 0.7 + k * 0.035
        o.append(box("vent", x0 - 0.002, x0 + 0.002, -0.08, 0.13, z, z + 0.012, RB, 0.0, 1))
    # drive hub + boom clamp on the -y face
    zb = 0.9; yb = -0.235
    o.append(cyl("hub", (-2.33, y0, zb), (-2.33, y0 - 0.05, zb), 0.065, CB, verts=24))
    o.append(box("bclamp", -2.46, -2.18, yb - 0.04, yb + 0.04, zb - 0.075, zb + 0.075, CB, 0.01, 2))
    # boom: white aluminium profile 100x55 with red film sleeves every other 0.5 m, rubber skirt, LEDs, end cap
    o.append(box("boom", -2.42, 2.46, yb - 0.0275, yb + 0.0275, zb - 0.05, zb + 0.05, WB, 0.016, 3))
    xs = -2.1
    k = 0
    while xs < 2.4:
        xe = min(xs + 0.5, 2.44)
        if k % 2 == 0:
            o.append(box("red", xs, xe, yb - 0.0285, yb + 0.0285, zb - 0.051, zb + 0.051, RD, 0.016, 3))
        xs = xe; k += 1
    o.append(box("skirt", -2.05, 2.44, yb - 0.01, yb + 0.01, zb - 0.085, zb - 0.05, RB, 0.004, 1))
    o.append(box("endcap", 2.44, 2.5, yb - 0.03, yb + 0.03, zb - 0.053, zb + 0.053, RB, 0.012, 2))
    for xl in (-1.2, -0.2, 0.8, 1.8):
        o.append(box("led", xl - 0.06, xl + 0.06, yb - 0.031, yb - 0.027, zb + 0.01, zb + 0.03, LD, 0.002, 1))
        o.append(box("ledb", xl - 0.06, xl + 0.06, yb + 0.027, yb + 0.031, zb + 0.01, zb + 0.03, LD, 0.002, 1))
    # boom rest post with rubber-lined fork
    xr = 2.3
    o.append(box("rplate", xr - 0.09, xr + 0.09, yb - 0.09, yb + 0.09, 0.0, 0.01, CB, 0.003, 1))
    o.append(box("rpost", xr - 0.04, xr + 0.04, yb - 0.04, yb + 0.04, 0.01, zb - 0.07, CB, 0.008, 2))
    o.append(box("fork", xr - 0.05, xr + 0.05, yb - 0.065, yb + 0.065, zb - 0.07, zb - 0.055, CB, 0.004, 1))
    for sy in (-1, 1):
        o.append(box("prong", xr - 0.04, xr + 0.04, yb + sy * 0.05 - 0.012, yb + sy * 0.05 + 0.012, zb - 0.06, zb + 0.06, CB, 0.006, 2))
        o.append(box("pad", xr - 0.035, xr + 0.035, yb + sy * 0.033 - 0.005, yb + sy * 0.033 + 0.005, zb - 0.05, zb + 0.04, RB, 0.002, 1))
    o.append(box("rpad", xr - 0.04, xr + 0.04, yb - 0.035, yb + 0.035, zb - 0.058, zb - 0.052, RB, 0.002, 1))
    # amber beacon on the cabinet cap
    o.append(cyl("bbase", (-2.33, 0.02, 1.04), (-2.33, 0.02, 1.06), 0.05, RB, verts=16))
    bc = lathe("beacon", [(0.0, 1.06), (0.042, 1.06), (0.042, 1.12), (0.03, 1.14), (0.0, 1.145)], BC, 16)
    bc.location = (-2.33, 0.02, 0.0); o.append(bc)
    finish("gate_barrier", o, author=AUTHOR,
           notes="boom barrier: orange painted steel cabinet (door +y, beacon on top) at -x, 4.9 m white aluminium "
                 "boom with red film bands, rubber skirt, red LEDs, closed position resting in a fork post at +x; "
                 "boom on the -y side of the cabinet; pivot axis x=-2.33 m, z=0.90 m (before grounding) for animation",
           tri_budget=60000)


BUILD = {k[6:]: v for k, v in globals().items() if k.startswith("build_")}

if __name__ == "__main__":
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    names = list(BUILD) if (not argv or argv == ["all"]) else argv
    import props_lib
    for nm in names:
        random.seed(7)
        props_lib._img_cache.clear()   # props_lib.reset() removes images but keeps its image cache -> stale refs
        BUILD[nm]()
