# W14 KIT props: procedural vehicles (coach, sat_truck). VEHICLE FRAME: nose +x, length along x, bottom centre at the
# origin (wheels on z = 0), right-hand traffic: passenger / curb side = -y.
#   blender -b --factory-startup -t 8 --python props_street_veh.py -- coach | sat_truck | all
import sys, os, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import props_lib as PL
from props_lib import *
from props_street import catmull, ribbon, lathe2, sq, torus, taper_box, ball, rrect, frame_ring
import bpy, bmesh
from mathutils import Vector, Matrix, Euler

TAU = 2 * math.pi
PI = math.pi


# ------------------------------------------------------------------------------------------------ palette materials
def palette_mat(name, cols, rough, metal, emissive=0.0, alpha=None):
    """material whose base colour (and emission) comes from a 64 px 2 x 2 swatch palette; swatch k at uv sw(k)"""
    m = mat(name, (1, 1, 1), rough, metal)
    im = bpy.data.images.new(name + "_pal", 64, 64, alpha=False)
    px = []
    for y in range(64):
        for x in range(64):
            c = cols[(y // 32) * 2 + (x // 32)]
            px += [c[0], c[1], c[2], 1.0]
    im.pixels = px
    im.pack()
    nt = m.node_tree
    b = nt.nodes.get("Principled BSDF")
    n = nt.nodes.new("ShaderNodeTexImage"); n.image = im; n.interpolation = "Closest"
    nt.links.new(n.outputs["Color"], b.inputs["Base Color"])
    if emissive:
        nt.links.new(n.outputs["Color"], b.inputs["Emission Color"])
        b.inputs["Emission Strength"].default_value = emissive
    return m


def sw(k):
    return ((k % 2 + 0.5) / 2, (k // 2 + 0.5) / 2)


def uv_const(ob, k):
    """all loops of ob -> the centre of palette swatch k"""
    me = ob.data
    if not me.uv_layers:
        me.uv_layers.new(name="UVMap")
    u = sw(k)
    for l in me.uv_layers[0].data:
        l.uv = u
    return ob


def P(ob, k):
    """apply modifiers + transforms, then palette uv"""
    apply_mods(ob); apply_tf(ob)
    return uv_const(ob, k)


def flip(ob):
    bm = bmesh.new(); bm.from_mesh(ob.data)
    bmesh.ops.reverse_faces(bm, faces=bm.faces)
    bm.to_mesh(ob.data); bm.free()
    return ob


# ------------------------------------------------------------------------------------------------ geometry helpers
def loft(name, secs):
    """closed loops secs[i] = [(x, y, z), ...] (same count) bridged in order + flat end caps (sharp rims)"""
    bm = bmesh.new()
    rings = [[bm.verts.new(p) for p in s] for s in secs]
    n = len(secs[0])
    for a, b in zip(rings, rings[1:]):
        for i in range(n):
            j = (i + 1) % n
            bm.faces.new((a[i], a[j], b[j], b[i]))
    f0 = bm.faces.new(rings[0][::-1]); f1 = bm.faces.new(rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    for f in (f0, f1):
        for e in f.edges:
            e.smooth = False
    for f in bm.faces:
        f.smooth = True
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me); bm.free()
    return link(bpy.data.objects.new(name, me))


def half_to_loop(half):
    """half profile [(y >= 0, z)] from bottom centre to roof centre -> full closed loop"""
    left = [(-y, z) for (y, z) in reversed(half[1:-1])]
    return half + left


def assign(ob, mats, fn):
    """fn(centre, normal) -> (material index, palette swatch or None) per face; writes material + uv"""
    for m in mats:
        ob.data.materials.append(m)
    bm = bmesh.new(); bm.from_mesh(ob.data)
    uvl = bm.loops.layers.uv.verify()
    for f in bm.faces:
        mi, k = fn(f.calc_center_median(), f.normal)
        f.material_index = mi
        u = sw(k) if k is not None else (0.0, 0.0)
        for l in f.loops:
            l[uvl].uv = u
    bm.to_mesh(ob.data); bm.free()
    return ob


def cut(ob, cutters):
    """boolean difference with several cutter objects (materials transferred from the cutters)"""
    bpy.context.view_layer.update()
    for c in cutters:
        md = ob.modifiers.new("bool", "BOOLEAN")
        md.operation = "DIFFERENCE"; md.object = c
        md.solver = "EXACT"
        try:
            md.material_mode = "TRANSFER"
        except Exception:
            pass
    apply_mods(ob)
    for c in cutters:
        bpy.data.objects.remove(c, do_unlink=True)
    return ob


def wheel(name, x, yc, side, tyre_m, rim_m, trim_m, R=0.5, w=0.29, dual_inner=False):
    """tyre + rim at axle x, tyre centre y = yc, side = +1 (rim faces +y) / -1. Returns parts"""
    hw = w / 2
    prof = [(0.29, -hw + 0.02), (0.36, -hw), (0.43, -hw - 0.004), (R - 0.03, -hw + 0.012), (R - 0.006, -hw + 0.04),
            (R, -hw + 0.07), (R, hw - 0.07), (R - 0.006, hw - 0.04), (R - 0.03, hw - 0.012), (0.43, hw + 0.004),
            (0.36, hw), (0.29, hw - 0.02)]
    t = lathe2(name + "_tyre", prof, tyre_m, verts=40, closed=True, caps=False, sm=50)
    parts = [t]
    # tread grooves (4 circumferential rings, slightly recessed look via dark thin bands is overkill: skip)
    if not dual_inner:
        rim = lathe2(name + "_rim", [(0.0, hw - 0.075), (0.07, hw - 0.075), (0.085, hw - 0.055), (0.15, hw - 0.05),
                                      (0.24, hw - 0.04), (0.275, hw - 0.012), (0.292, hw - 0.004), (0.292, -hw + 0.03),
                                      (0.0, -hw + 0.03)], rim_m, verts=40, sm=40)
        parts.append(rim)
        hub = lathe2(name + "_hub", [(0.0, hw - 0.075), (0.065, hw - 0.075), (0.065, hw - 0.03), (0.05, hw - 0.012),
                                      (0.0, hw - 0.008)], rim_m, verts=20, sm=40)
        parts.append(hub)
        for k in range(10):
            a = TAU * k / 10
            p0 = Vector((0.1 * math.cos(a), 0.1 * math.sin(a), hw - 0.06))
            parts.append(cyl(name + "_nut", p0, p0 + Vector((0, 0, 0.022)), 0.012, rim_m, verts=6))
        for k in range(10):
            a = TAU * (k + 0.5) / 10
            c = Vector((0.2 * math.cos(a), 0.2 * math.sin(a), hw - 0.039))
            parts.append(cyl(name + "_hole", c, c + Vector((0, 0, 0.004)), 0.032, trim_m, verts=10))
    else:
        parts.append(lathe2(name + "_rimi", [(0.0, -hw + 0.03), (0.292, -hw + 0.03), (0.292, hw - 0.03), (0.0, hw - 0.03)],
                            rim_m, verts=32))
    M = Matrix.Translation((x, yc, R)) @ Matrix.Rotation(-side * PI / 2, 4, "X")
    for o in parts:
        o.matrix_world = M @ o.matrix_world
    return parts


def panel(name, cx, y, z0, z1, x0, x1, m, th=0.006, bev=0.004, side=-1):
    """thin slab on a side face (outer face at y + side*th)"""
    ya, yb = (y, y + side * th)
    return box(name, x0, x1, min(ya, yb), max(ya, yb), z0, z1, m, bev, 2)


def palette_safety(parts):
    """any part still without UVs whose material is a palette material -> swatch 0 (else finish() box-projects it)"""
    for o in parts:
        if o and o.type == "MESH" and not o.data.uv_layers and any(
                m and m.node_tree and any(n.type == "TEX_IMAGE" and n.image and n.image.name.endswith("_pal")
                                          for n in m.node_tree.nodes) for m in o.data.materials):
            P(o, 0)
    return parts


# ------------------------------------------------------------------------------------------------ COACH
def p_coach():
    reset()
    paint = palette_mat("CarBody_Paint", [(0.93, 0.93, 0.92), (0.05, 0.20, 0.42), (0.62, 0.66, 0.70), (0.55, 0.56, 0.57)],
                        0.22, 0.0)
    glass = mat("Glass_Window", (0.015, 0.02, 0.025), 0.04, 0.0, alpha=0.45)
    tyre = mat("Tyre_Rubber", (0.025, 0.025, 0.025), 0.85, 0.0)
    alu = mat("Alumin_Wheel", (0.78, 0.79, 0.8), 0.25, 1.0)
    lamp = palette_mat("Light_Lamp", [(1.0, 0.97, 0.9), (0.85, 0.02, 0.02), (1.0, 0.5, 0.02), (0.55, 0.22, 0.02)],
                       0.15, 0.0, emissive=2.5)
    trim = mat("Plastic_Trim", (0.025, 0.026, 0.028), 0.5, 0.0)
    MI = {"paint": 0, "glass": 1, "trim": 2, "lamp": 3}
    W2, ZB, H = 1.25, 0.32, 3.45
    # half profile, bottom centre -> roof centre; side z levels carry the material borders
    half = [(0.0, ZB), (0.6, ZB), (W2 - 0.05, ZB), (W2 - 0.015, ZB + 0.012), (W2, ZB + 0.05)]
    def side_y(z):
        return W2 if z <= 1.9 else W2 - 0.05 * (z - 1.9) / 1.25
    for z in (0.40, 0.45, 0.75, 1.10, 1.50, 1.62, 1.78, 1.84, 1.88, 1.92, 2.5, 2.93, 3.05, 3.10, 3.12):
        half.append((side_y(z), z))
    yr = side_y(3.15); rt = 0.28
    for a in (0, 12, 24, 36, 48, 60, 72, 84, 90):
        aa = math.radians(a)
        half.append((yr - rt + rt * math.cos(aa), 3.15 + (H - 0.02 - 3.15) * math.sin(aa)))
    half += [(0.45, H - 0.005), (0.0, H)]
    loop = half_to_loop(half)
    ZC, HH = (ZB + H) / 2, (H - ZB) / 2
    pillars = [5.60, 2.75, 1.40, 0.05, -1.30, -2.65, -4.00, -5.35]
    xs = set([-5.8, -5.5, 5.62, 5.7, 4.2, 4.26, 4.69, 4.75, 5.14, 5.2, 4.3, 3.0, 0.0, -3.0])
    for p in pillars:
        xs.add(round(p - 0.04, 3)); xs.add(round(p + 0.04, 3))
    secs = []
    for t in (0.0, 0.35, 0.6, 0.8, 0.92, 1.0):          # rear rounding, s up to 0.16
        s = 0.16 * (1 - math.sqrt(max(0.0, 1 - (1 - t) ** 2)))
        secs.append((-6.0 + 0.2 * t, s))
    for x in sorted(xs):
        if -5.8 < x < 5.7:
            secs.append((x, 0.0))
    for t in (0.0, 0.25, 0.45, 0.62, 0.76, 0.87, 0.94, 0.98, 1.0):   # front rounding, s up to 0.24
        s = 0.24 * (1 - math.sqrt(max(0.0, 1 - t * t)))
        secs.append((5.7 + 0.3 * t, s))
    pts = []
    for (x, s) in secs:
        fy, fz = (W2 - s) / W2, (HH - s) / HH
        pts.append([(x, y * fy, ZC + (z - ZC) * fz) for (y, z) in loop])
    body = loft("body", pts)

    def rule(c, n):
        x, y, z = c
        if z < 0.40 or n.z < -0.7:
            return MI["trim"], None
        if x > 5.705:                                        # front rounding zone: wrap-round screen + header
            if 1.05 < z < 2.92:
                return MI["glass"], None
            if 2.92 < z < 3.2:
                return MI["trim"], None
        if 5.62 < x < 5.705 and 1.05 < z < 3.2:
            return MI["trim"], None                          # A-pillar
        if y < 0 and 4.2 < x < 5.2 and 0.45 < z < 3.10:      # passenger door (curb side -y)
            if 0.75 < z < 3.05 and (4.26 < x < 4.69 or 4.75 < x < 5.14):
                return MI["glass"], None
            return MI["trim"], None
        if 1.92 < z < 3.12 and -5.5 < x < 5.62 and abs(n.y) > 0.5:
            for p in pillars:
                if abs(x - p) < 0.04:
                    return MI["trim"], None
            return MI["glass"], None
        if 1.62 < z < 1.78:
            return MI["paint"], 1
        if 1.84 < z < 1.88:
            return MI["paint"], 2
        return MI["paint"], 0
    assign(body, [paint, glass, trim, lamp], rule)
    # rake the front: top of the nose leans back (applied after the material layout)
    k = 0.10
    for v in body.data.vertices:
        x, z = v.co.x, v.co.z
        if x > 4.6 and z > 0.5:
            f = min(1.0, (x - 4.6) / 1.4)
            f = f * f * (3 - 2 * f)
            v.co.x = x - k * (z - 0.5) * f
    smooth(body, 30)
    # wheel arches (cut 0.45 m deep from each side; well faces black)
    axles = [3.40, -2.60, -3.95]
    cutters = []
    for ax in axles:
        for sgn in (-1, 1):
            c = cyl("arch", (ax, sgn * (W2 + 0.2), 0.5), (ax, sgn * (W2 - 0.45), 0.5), 0.565, trim, verts=40)
            c.modifiers.clear()
            cutters.append(c)
    cut(body, cutters)
    parts = [body]
    # arch lips (black rubber edge)
    for ax in axles:
        for sgn in (-1, 1):
            pts_ = [(ax + 0.575 * math.cos(a), sgn * (W2 + 0.004), 0.5 + 0.575 * math.sin(a))
                    for a in [math.radians(d) for d in range(-18, 199, 9)] if 0.5 + 0.575 * math.sin(a) > ZB + 0.01]
            parts.append(tube("lip", pts_, 0.018, trim, verts=8))
    # front plane helpers: x = 6.0 - k * (z - 0.5) above z 0.5
    def fx(z):
        return 6.0 - k * max(0.0, z - 0.5)
    ang = math.atan(k)
    def front_panel(name, y0, y1, z0, z1, m, kk=None, off=0.004, th=0.01, bev=0.006):
        zc = (z0 + z1) / 2
        o = boxc(name, (fx(zc) + off * math.cos(ang), (y0 + y1) / 2, zc + off * math.sin(ang)),
                 (th, y1 - y0, (z1 - z0) / math.cos(ang)), m, bev=bev, seg=2, rot=(0, -ang, 0))
        if kk is not None:
            P(o, kk)
        return o
    parts.append(front_panel("wscreen", -0.99, 0.99, 1.05, 2.92, glass, off=0.001))
    parts.append(front_panel("header", -0.97, 0.97, 2.94, 3.20, trim, off=0.002))
    parts.append(front_panel("display", -0.70, 0.70, 2.98, 3.16, lamp, kk=3, off=0.008, th=0.008))
    for sgn in (-1, 1):
        parts.append(front_panel("hl_bez", sgn * 0.52, sgn * 0.98, 0.70, 0.94, trim, off=0.003) if sgn > 0 else
                     front_panel("hl_bez", -0.98, -0.52, 0.70, 0.94, trim, off=0.003))
        ya, yb = sorted((sgn * 0.56, sgn * 0.80))
        parts.append(front_panel("hl", ya, yb, 0.74, 0.90, lamp, kk=0, off=0.008, th=0.008))
        ya, yb = sorted((sgn * 0.82, sgn * 0.95))
        parts.append(front_panel("ind", ya, yb, 0.74, 0.90, lamp, kk=2, off=0.008, th=0.008))
        # wipers
        w = boxc("wiper", (fx(1.12) + 0.03, sgn * 0.45 - 0.1, 1.25), (0.012, 0.02, 0.85), trim, bev=0.004,
                 rot=(math.radians(-sgn * 62), -ang, 0))
        parts.append(w)
        # roof marker lamps
        ya, yb = sorted((sgn * 0.78, sgn * 0.9))
        parts.append(front_panel("mark", ya, yb, 3.205, 3.225, lamp, kk=2, off=0.004, th=0.01, bev=0.003))
    parts.append(front_panel("grille", -0.46, 0.46, 0.72, 0.92, trim, off=0.003))
    for i in range(4):
        z = 0.745 + i * 0.045
        parts.append(front_panel("gslat", -0.44, 0.44, z, z + 0.018, paint, kk=3, off=0.007, th=0.006, bev=0.002))
    parts.append(box("bumper_f", 5.90, 6.06, -1.2, 1.2, 0.34, 0.63, trim, 0.04, 3))
    parts.append(P(box("plate_f", 6.06, 6.068, -0.26, 0.26, 0.42, 0.53, paint, 0.004, 1), 0))
    # rear: window, louvres, lamps, bumper, plate
    parts.append(box("rwin", -6.008, -5.99, -0.88, 0.88, 2.25, 3.05, glass, 0.01, 2))
    parts.append(box("louv_bg", -6.006, -5.99, -0.85, 0.85, 0.78, 1.52, trim, 0.006, 2))
    for i in range(8):
        z = 0.82 + i * 0.085
        parts.append(P(boxc("louv", (-6.012, 0, z + 0.02), (0.012, 1.62, 0.035), paint, bev=0.004,
                            rot=(0, math.radians(30), 0)), 0))
    for sgn in (-1, 1):
        ya, yb = sorted((sgn * 0.80, sgn * 0.98))
        parts.append(box("tl_bez", -6.006, -5.99, ya - 0.02, yb + 0.02, 0.58, 1.68, trim, 0.006, 2))
        parts.append(P(box("tl_red", -6.014, -6.0, ya, yb, 1.05, 1.64, lamp, 0.004, 1), 1))
        parts.append(P(box("tl_amb", -6.014, -6.0, ya, yb, 0.82, 1.02, lamp, 0.004, 1), 2))
        parts.append(P(box("tl_rev", -6.014, -6.0, ya, yb, 0.62, 0.79, lamp, 0.004, 1), 0))
        parts.append(P(box("rmark", -6.0, -5.95, ya, yb, 3.20, 3.23, lamp, 0.004, 1), 1))
    parts.append(box("bumper_r", -6.06, -5.92, -1.2, 1.2, 0.34, 0.58, trim, 0.04, 3))
    parts.append(P(box("plate_r", -6.068, -6.06, -0.26, 0.26, 0.40, 0.51, paint, 0.004, 1), 0))
    # luggage-bay hatches (slightly proud, bevelled = panel gaps) + handles, both sides
    hatches = [(-1.86, 0.02), (0.04, 1.92), (1.94, 3.82), (-5.75, -4.62)]
    for sgn in (-1, 1):
        for (x0, x1) in hatches:
            ya = sgn * W2
            parts.append(P(box("hatch", x0, x1, min(ya, ya + sgn * 0.006), max(ya, ya + sgn * 0.006), 0.46, 1.50,
                               paint, 0.006, 2), 0))
            xm = (x0 + x1) / 2
            parts.append(box("hhandle", xm - 0.12, xm + 0.12, min(ya + sgn * 0.006, ya + sgn * 0.014),
                             max(ya + sgn * 0.006, ya + sgn * 0.014), 0.52, 0.56, trim, 0.004, 1))
        # side marker lamps along the skirt
        for xm in (-4.3, -1.0, 2.2, 4.0):
            ya = sgn * (W2 + 0.004)
            parts.append(P(box("smark", xm - 0.05, xm + 0.05, min(ya, ya + sgn * 0.012), max(ya, ya + sgn * 0.012),
                               0.47, 0.50, lamp, 0.003, 1), 2))
    # door handle strip + step light on the door
    # rabbit-ear mirrors
    for sgn in (-1, 1):
        arm = [(5.62, sgn * 0.98, 3.17), (5.95, sgn * 1.12, 3.20), (6.22, sgn * 1.28, 3.08), (6.30, sgn * 1.33, 2.80),
               (6.30, sgn * 1.33, 2.62)]
        parts.append(tube("marm", catmull(arm, 5), 0.024, trim, verts=10))
        parts.append(box("mbase", 5.55, 5.70, min(sgn * 0.9, sgn * 1.05), max(sgn * 0.9, sgn * 1.05), 3.13, 3.21, trim,
                         0.02, 2))
        head = taper_box("mhead", (6.31, sgn * 1.33, 2.16), (0.11, 0.2), (0.11, 0.2), 0.46, trim, bev=0.035, seg=3)
        parts.append(head)
        parts.append(box("mglass", 6.248, 6.256, sgn * 1.33 - 0.085, sgn * 1.33 + 0.085, 2.19, 2.59, glass, 0.01, 1))
    # roof: AC pod, hatches, antenna
    parts.append(P(taper_box("ac", (-1.2, 0, H - 0.02), (2.6, 1.55), (2.4, 1.4), 0.17, paint, bev=0.06, seg=3), 3))
    for xh in (2.2, -3.6):
        parts.append(box("rhatch", xh - 0.3, xh + 0.3, -0.3, 0.3, H - 0.01, H + 0.04, trim, 0.012, 2))
    # interior seen through the tinted glass: light-grey liner (inward facing) + seat rows + dash
    liner = P(box("liner", -5.6, 5.3, -1.14, 1.14, 1.45, 3.22, paint, 0.0), 3)
    parts.append(flip(liner))
    parts.append(box("floor", -5.6, 5.3, -1.14, 1.14, 1.42, 1.46, trim, 0.0))
    x = 4.0
    while x > -5.3:
        for sgn in (-1, 1):
            ya, yb = sorted((sgn * 0.22, sgn * 1.08))
            parts.append(box("seat", x - 0.06, x + 0.06, ya, yb, 1.80, 2.52, trim, 0.03, 2))
            parts.append(box("cush", x - 0.05, x + 0.40, ya, yb, 1.80, 1.92, trim, 0.03, 2))
        x -= 0.86
    parts.append(box("dash", 5.05, 5.55, -1.1, 1.1, 1.0, 1.35, trim, 0.05, 2))
    parts.append(box("dseat", 4.55, 4.75, 0.35, 0.85, 1.25, 2.15, trim, 0.05, 2))
    parts.append(torus("swheel", 0.22, 0.018, trim, c=(5.0, 0.6, 1.5), rot=(0, math.radians(60), 0), verts=20, minor=6))
    # wheels: front single, drive dual, tag single
    for (ax, dual) in ((3.40, False), (-2.60, True), (-3.95, False)):
        for sgn in (-1, 1):
            parts += wheel("wf", ax, sgn * 1.065, sgn, tyre, alu, trim)
            if dual:
                parts += wheel("wi", ax, sgn * 0.765, sgn, tyre, alu, trim, dual_inner=True)
        parts.append(cyl("axle", (ax, -0.75, 0.5), (ax, 0.75, 0.5), 0.07, trim, verts=10))
    return finish("coach", palette_safety(parts), source="procedural (Blender, props_street_veh.py)", licence="n/a (procedural)",
                  notes="modern European touring coach, 12 m, 3 axles (front, drive with twin tyres, tag). Nose +x; "
                        "passenger door on the -y (curb) side ahead of the front axle; flush tinted glazing "
                        "(alpha 0.45) with black pillars and a simple interior (inward-facing liner + seat rows); "
                        "blank destination display (Light_Lamp palette, dim amber), rabbit-ear mirrors reach x +6.36. "
                        "CarBody_Paint / Light_Lamp colours come from 2 x 2 palette textures (64 px).",
                  tri_budget=150000)


# ------------------------------------------------------------------------------------------------ SAT TRUCK
def p_sat_truck():
    reset()
    paint = palette_mat("CarBody_Paint", [(0.93, 0.93, 0.92), (0.50, 0.06, 0.10), (0.20, 0.22, 0.25), (0.70, 0.71, 0.72)],
                        0.25, 0.0)
    glass = mat("Glass_Window", (0.015, 0.02, 0.025), 0.04, 0.0, alpha=0.45)
    tyre = mat("Tyre_Rubber", (0.025, 0.025, 0.025), 0.85, 0.0)
    alu = mat("Alumin_Wheel", (0.78, 0.79, 0.8), 0.25, 1.0)
    lamp = palette_mat("Light_Lamp", [(1.0, 0.97, 0.9), (0.85, 0.02, 0.02), (1.0, 0.5, 0.02), (0.9, 0.9, 0.9)],
                       0.15, 0.0, emissive=2.5)
    trim = mat("Plastic_Trim", (0.025, 0.026, 0.028), 0.5, 0.0)
    MI = {"paint": 0, "glass": 1, "trim": 2, "lamp": 3}
    parts = []
    # ---------------- cab (cab-over), x 2.15 .. 4.25
    W2, ZB, H = 1.24, 0.95, 3.05
    half = [(0.0, ZB), (0.7, ZB), (W2 - 0.04, ZB), (W2 - 0.012, ZB + 0.012), (W2, ZB + 0.04)]
    def side_y(z):
        return W2 if z <= 1.9 else W2 - 0.06 * (z - 1.9) / 1.1
    for z in (1.0, 1.3, 1.55, 1.70, 1.76, 1.95, 2.4, 2.80, 2.86):
        half.append((side_y(z), z))
    yr, rt = side_y(2.90), 0.16
    for a in (0, 18, 36, 54, 72, 90):
        aa = math.radians(a)
        half.append((yr - rt + rt * math.cos(aa), 2.90 + (H - 0.01 - 2.90) * math.sin(aa)))
    half += [(0.5, H - 0.003), (0.0, H)]
    loop = half_to_loop(half)
    ZC, HH = (ZB + H) / 2, (H - ZB) / 2
    secs = []
    for t in (0.0, 0.5, 0.85, 1.0):
        s = 0.06 * (1 - math.sqrt(max(0.0, 1 - (1 - t) ** 2)))
        secs.append((2.15 + 0.06 * t, s))
    for x in (2.55, 2.62, 2.66, 3.62, 3.68, 3.76):
        secs.append((x, 0.0))
    for t in (0.0, 0.25, 0.45, 0.62, 0.76, 0.87, 0.94, 0.98, 1.0):
        s = 0.16 * (1 - math.sqrt(max(0.0, 1 - t * t)))
        secs.append((4.03 + 0.22 * t, s))
    pts = []
    for (x, s) in secs:
        fy, fz = (W2 - s) / W2, (HH - s) / HH
        pts.append([(x, y * fy, ZC + (z - ZC) * fz) for (y, z) in loop])
    cab = loft("cab", pts)
    def rule(c, n):
        x, y, z = c
        if n.z < -0.7:
            return MI["trim"], None
        if x > 4.035 and 1.92 < z < 2.86:
            return MI["glass"], None                     # wrap-round windscreen corners
        if 3.76 < x < 4.035 and 1.95 < z < 2.86:
            return MI["trim"], None                      # A-pillar
        if 2.66 < x < 3.62 and 1.95 < z < 2.80:
            return MI["glass"], None                     # door window
        if (2.62 < x < 2.66 or 3.62 < x < 3.68) and 1.0 < z < 2.86:
            return MI["trim"], None                      # door seams / window frame
        if 1.55 < z < 1.70:
            return MI["paint"], 1
        if 1.70 < z < 1.76:
            return MI["paint"], 2
        return MI["paint"], 0
    assign(cab, [paint, glass, trim, lamp], rule)
    k = 0.06
    for v in cab.data.vertices:
        if v.co.x > 3.4 and v.co.z > 1.2:
            f = min(1.0, (v.co.x - 3.4) / 0.85); f = f * f * (3 - 2 * f)
            v.co.x -= k * (v.co.z - 1.2) * f
    smooth(cab, 30)
    c = cyl("arch", (2.9, -1.5, 0.5), (2.9, 1.5, 0.5), 0.58, trim, verts=40); c.modifiers.clear()
    cut(cab, [c])
    parts.append(cab)
    def fx(z):
        return 4.25 - k * max(0.0, z - 1.2)
    ang = math.atan(k)
    def front_panel(name, y0, y1, z0, z1, m, kk=None, off=0.004, th=0.01, bev=0.006):
        zc = (z0 + z1) / 2
        o = boxc(name, (fx(zc) + off, (y0 + y1) / 2, zc), (th, y1 - y0, (z1 - z0) / math.cos(ang)), m, bev=bev, seg=2,
                 rot=(0, -ang, 0))
        if kk is not None:
            P(o, kk)
        return o
    parts.append(front_panel("wscreen", -1.06, 1.06, 1.95, 2.84, glass, off=0.001))
    parts.append(front_panel("grille", -0.82, 0.82, 1.12, 1.82, trim, off=0.003))
    for i in range(7):
        z = 1.17 + i * 0.09
        parts.append(front_panel("gslat", -0.78, 0.78, z, z + 0.035, paint, kk=2, off=0.01, th=0.008, bev=0.003))
    parts.append(front_panel("visor", -1.12, 1.12, 2.88, 2.96, trim, off=0.06, th=0.12, bev=0.01))
    # bumper with lamps, step, plate
    parts.append(box("bumper", 4.05, 4.33, -1.23, 1.23, 0.42, 1.0, trim, 0.05, 3))
    for sgn in (-1, 1):
        ya, yb = sorted((sgn * 0.70, sgn * 1.12))
        parts.append(P(box("hl", 4.325, 4.338, ya, yb, 0.78, 0.94, lamp, 0.006, 1), 0))
        ya, yb = sorted((sgn * 1.0, sgn * 1.13))
        parts.append(P(box("ind", 4.325, 4.338, ya, yb, 0.62, 0.74, lamp, 0.004, 1), 2))
        parts.append(box("step", 3.50, 3.98, min(sgn * 1.0, sgn * 1.22), max(sgn * 1.0, sgn * 1.22), 0.55, 0.60,
                         trim, 0.01, 1))
        # mirrors on arms from the A-pillar
        parts.append(tube("marm", [(3.98, sgn * 1.17, 2.62), (4.02, sgn * 1.30, 2.62), (4.02, sgn * 1.33, 2.45)],
                          0.018, trim, verts=8))
        parts.append(taper_box("mhead", (4.02, sgn * 1.33, 1.98), (0.09, 0.19), (0.09, 0.19), 0.45, trim, bev=0.03))
        parts.append(box("mglass", 3.967, 3.976, sgn * 1.33 - 0.075, sgn * 1.33 + 0.075, 2.02, 2.40, glass, 0.008, 1))
        # door handle + cab mudguard arc
        ya = sgn * (W2 + 0.002)
        parts.append(box("dhandle", 3.35, 3.52, min(ya, ya + sgn * 0.02), max(ya, ya + sgn * 0.02), 1.80, 1.84, trim,
                         0.008, 1))
    parts.append(P(box("plate", 4.33, 4.338, -0.26, 0.26, 0.48, 0.59, paint, 0.004, 1), 0))
    # cab interior seen through the glass: inward-facing graphite liner, dash, seats, steering wheel
    parts.append(flip(P(box("cliner", 2.24, 3.85, -1.12, 1.12, 1.02, 2.92, paint, 0.0), 2)))
    parts.append(box("cdash", 3.55, 3.84, -1.1, 1.1, 1.55, 1.88, trim, 0.04, 2))
    for sgn in (-1, 1):
        ya, yb = sorted((sgn * 0.25, sgn * 0.85))
        parts.append(box("cseat", 2.55, 2.70, ya, yb, 1.55, 2.45, trim, 0.05, 2))
        parts.append(box("ccush", 2.55, 3.0, ya, yb, 1.45, 1.6, trim, 0.04, 2))
    parts.append(torus("swheel", 0.2, 0.016, trim, c=(3.45, 0.55, 1.95), rot=(0, math.radians(55), 0), verts=20, minor=6))
    # ---------------- chassis, skirts, fuel tank, rear underrun
    for sgn in (-1, 1):
        parts.append(box("rail", -4.05, 3.95, min(sgn * 0.38, sgn * 0.47), max(sgn * 0.38, sgn * 0.47), 0.72, 0.98,
                         trim, 0.01, 1))
        parts.append(box("skirt", -0.65, 2.15, min(sgn * 1.20, sgn * 1.23), max(sgn * 1.20, sgn * 1.23), 0.52, 1.06,
                         trim, 0.01, 2))
    parts.append(box("underrun", -4.25, -4.12, -1.15, 1.15, 0.42, 0.58, trim, 0.02, 2))
    # ---------------- box body x -4.25 .. 2.05
    X0, X1, BZ0, BZ1, BW = -4.25, 2.05, 1.06, 3.25, 1.25
    parts.append(P(box("box", X0, X1, -BW, BW, BZ0, BZ1, paint, 0.05, 3), 0))
    parts.append(box("boxbase", X0 + 0.02, X1 - 0.02, -BW + 0.01, BW - 0.01, 0.98, 1.08, trim, 0.01, 1))
    for sgn in (-1, 1):
        ya = sgn * BW
        def side_slab(name, x0, x1, z0, z1, m, kk=None, th=0.006, bev=0.004, extra=0.0):
            o = box(name, x0, x1, min(ya, ya + sgn * (th + extra)), max(ya, ya + sgn * (th + extra)), z0, z1, m, bev, 2)
            return P(o, kk) if kk is not None else o
        parts.append(side_slab("stripe1", X0 + 0.06, X1 - 0.06, 1.55, 1.70, paint, 1, th=0.003, bev=0.001))
        parts.append(side_slab("stripe2", X0 + 0.06, X1 - 0.06, 1.70, 1.76, paint, 2, th=0.003, bev=0.001))
        # lower equipment lockers with hinges + handles
        for (x0, x1) in ((-0.62, 0.40), (0.44, 1.98), (-4.15, -3.25)):
            parts.append(side_slab("locker", x0, x1, 1.12, 1.50, paint, 3, th=0.008))
            parts.append(side_slab("lhinge", x0 + 0.03, x1 - 0.03, 1.46, 1.49, alu, None, th=0.016, bev=0.006))
            xm = (x0 + x1) / 2
            parts.append(side_slab("lhandle", xm - 0.08, xm + 0.08, 1.18, 1.22, trim, None, th=0.022, bev=0.006))
        # side marker lamps
        for xm in (-3.6, -1.6, 0.4, 1.9):
            parts.append(side_slab("smark", xm - 0.05, xm + 0.05, 1.0, 1.04, lamp, 2, th=0.015, bev=0.003))
    # curb-side (-y) crew door with window, handle, fold-down step
    ya = -BW
    parts.append(P(box("cdoor", 0.95, 1.80, ya - 0.008, ya, 1.12, 3.02, paint, 0.006, 2), 3))
    parts.append(box("cdwin", 1.12, 1.63, ya - 0.012, ya - 0.006, 2.30, 2.82, glass, 0.01, 1))
    parts.append(box("cdhandle", 1.66, 1.72, ya - 0.03, ya - 0.008, 1.95, 2.12, trim, 0.008, 1))
    for xh, zh in ((0.97, 1.4), (0.97, 2.7)):
        parts.append(cyl("cdhinge", (xh, ya - 0.012, zh - 0.05), (xh, ya - 0.012, zh + 0.05), 0.012, alu, verts=8))
    parts.append(box("cdstep", 1.0, 1.75, -BW - 0.05, -BW + 0.05, 0.62, 0.66, alu, 0.01, 1))
    parts.append(box("cdstep2", 1.0, 1.75, -BW - 0.05, -BW + 0.05, 0.92, 0.96, alu, 0.01, 1))
    # street side (+y) roller shutter bay at the rear
    ya = BW
    parts.append(box("shframe", -3.95, -2.35, ya, ya + 0.012, 1.55, 3.02, trim, 0.006, 1))
    for i in range(24):
        z = 1.58 + i * 0.06
        parts.append(P(box("slat", -3.92, -2.38, ya + 0.008, ya + 0.016, z, z + 0.055, paint, 0.006, 1), 3))
    # rear doors, lamps, ladder
    parts.append(P(box("rdoorL", X0 - 0.008, X0, -1.15, -0.005, 1.12, 3.15, paint, 0.006, 2), 0))
    parts.append(P(box("rdoorR", X0 - 0.008, X0, 0.005, 1.15, 1.12, 3.15, paint, 0.006, 2), 0))
    for sgn in (-1, 1):
        for zb in (1.3, 2.2, 2.95):
            parts.append(cyl("rhinge", (X0 - 0.012, sgn * 1.14, zb - 0.06), (X0 - 0.012, sgn * 1.14, zb + 0.06), 0.014,
                             alu, verts=8))
        parts.append(box("rbar", X0 - 0.03, X0 - 0.012, sgn * 0.08 - 0.015, sgn * 0.08 + 0.015, 1.25, 3.0, alu, 0.008, 1))
        ya, yb = sorted((sgn * 0.82, sgn * 1.12))
        parts.append(box("tl_bez", -4.27, -4.20, ya - 0.02, yb + 0.02, 0.60, 0.80, trim, 0.01, 1))
        parts.append(P(box("tl_red", -4.278, -4.268, ya, yb - 0.12, 0.63, 0.77, lamp, 0.004, 1), 1))
        parts.append(P(box("tl_amb", -4.278, -4.268, yb - 0.11, yb, 0.63, 0.77, lamp, 0.004, 1), 2))
        parts.append(P(box("rmark", X0 - 0.01, X0 + 0.04, ya, yb, 3.20, 3.235, lamp, 0.004, 1), 1))
    parts.append(P(box("plate_r", -4.28, -4.272, -0.26, 0.26, 0.40, 0.51, paint, 0.004, 1), 0))
    # rear mudguards over the dual wheels
    for sgn in (-1, 1):
        arc = [(1.3 - 0.6 * math.cos(math.radians(a)), 0.5 + 0.6 * math.sin(math.radians(a))) for a in range(15, 166, 10)]
        mg = ribbon("mguard", arc, 0.01, -0.3, 0.3, trim, 0.003)
        mg.matrix_world = Matrix.Translation((0, sgn * 0.98, 0)) @ Matrix.Rotation(PI / 2, 4, "Z") @ mg.matrix_world
        parts.append(mg)
    # roof: walkway, rails, AC units, ladder at the rear
    parts.append(box("walk", -3.9, -0.2, -0.35, 0.35, BZ1, BZ1 + 0.02, alu, 0.006, 1))
    for sgn in (-1, 1):
        yr_ = sgn * (BW - 0.06)
        parts.append(tube("rail", [(X0 + 0.1, yr_, BZ1 + 0.14), (X1 - 0.1, yr_, BZ1 + 0.14)], 0.016, alu, verts=8))
        for xp in [X0 + 0.1 + i * (X1 - X0 - 0.2) / 6 for i in range(7)]:
            parts.append(cyl("post", (xp, yr_, BZ1), (xp, yr_, BZ1 + 0.14), 0.013, alu, verts=8))
    parts.append(P(taper_box("ac1", (-3.2, 0.0, BZ1), (0.9, 0.8), (0.85, 0.75), 0.24, paint, bev=0.04, seg=2), 3))
    parts.append(P(taper_box("ac2", (-2.1, 0.0, BZ1), (0.9, 0.8), (0.85, 0.75), 0.24, paint, bev=0.04, seg=2), 3))
    parts.append(P(taper_box("gen_box", (1.5, 0.0, BZ1), (0.7, 1.6), (0.68, 1.58), 0.12, paint, bev=0.03, seg=2), 3))
    for sgn in (-1, 1):
        parts.append(cyl("ladder", (X0 - 0.05, sgn * 0.22 - 0.85, 0.75), (X0 - 0.05, sgn * 0.22 - 0.85, BZ1 + 0.14),
                         0.016, alu, verts=8))
    for i in range(9):
        z = 0.85 + i * 0.28
        parts.append(cyl("rung", (X0 - 0.05, -1.07, z), (X0 - 0.05, -0.63, z), 0.012, alu, verts=8))
    # ---------------- satellite uplink dish on an az/el positioner (dish plane tilted 30 deg, facing forward)
    R, F = 0.90, 0.72
    def dz(r):
        return r * r / (4 * F)
    front = [(R * i / 10, dz(R * i / 10)) for i in range(11)]
    back = [(r, z - 0.035) for (r, z) in reversed(front)]
    prof = [(0.0, dz(0))] + front[1:] + [(R + 0.012, dz(R) + 0.005), (R + 0.014, dz(R) - 0.03)] + back[:-1] + [(0.0, -0.035)]
    dish = lathe2("dish", prof, paint, verts=48, sm=40)
    dp = [dish]
    dp.append(lathe2("hub", [(0.0, -0.035), (0.22, -0.035), (0.20, -0.12), (0.0, -0.12)], paint, verts=20))
    for kk in range(8):
        a = TAU * kk / 8
        rib = ribbon("rib", [(0.2, -0.1), (0.5, -0.02 + dz(0.5) - 0.04), (0.85, dz(0.85) - 0.05)], 0.03, -0.012, 0.012,
                     paint, 0.003)
        rib.matrix_world = Matrix.Rotation(a, 4, "Z") @ Matrix.Rotation(PI / 2, 4, "Z") @ rib.matrix_world
        dp.append(rib)
    # feed boom from the lower rim (local +x) to the focus, feed horn + LNB
    dp.append(tube("boom", [(R * 0.92, 0.0, dz(R * 0.92) + 0.01), (0.05, 0.0, F - 0.12)], 0.022, alu, verts=10))
    for sy in (-1, 1):
        dp.append(tube("strut", [(R * 0.6, sy * R * 0.6, dz(R * 0.85)), (0.03, sy * 0.03, F - 0.12)], 0.012, alu, verts=8))
    dp.append(cyl("feed", (0, 0, F - 0.16), (0, 0, F - 0.02), 0.05, alu, r1=0.065, verts=16))
    dp.append(box("lnb", -0.06, 0.06, -0.06, 0.06, F - 0.26, F - 0.15, paint, 0.012, 2))
    th = math.radians(30)
    x0d, z0d = 0.55, 3.56
    Md = Matrix.Translation((x0d, 0, z0d)) @ Matrix.Rotation(th, 4, "Y")
    for o in dp:
        bpy.context.view_layer.update()
        o.matrix_world = Md @ o.matrix_world
        if o.data.materials and o.data.materials[0] == paint:
            P(o, 3)
        parts.append(o)
    # positioner: turntable + column + elevation actuator
    parts.append(P(lathe2("turntable", [(0.0, BZ1), (0.42, BZ1), (0.42, BZ1 + 0.06), (0.36, BZ1 + 0.12), (0.0, BZ1 + 0.12)],
                          paint, verts=32), 3))
    hubw = Md @ Vector((0, 0, -0.12))
    parts.append(P(taper_box("column", (x0d - 0.05, 0, BZ1 + 0.1), (0.36, 0.42), (0.26, 0.34),
                             hubw.z - BZ1 - 0.08, paint, bev=0.03), 3))
    low = Md @ Vector((R * 0.55, 0, dz(R * 0.55) - 0.05))
    parts.append(cyl("jack", (x0d + 0.3, 0, BZ1 + 0.1), tuple(low), 0.035, alu, verts=10))
    # ---------------- wheels: front single, rear dual
    for sgn in (-1, 1):
        parts += wheel("wf", 2.9, sgn * 1.035, sgn, tyre, alu, trim)
        parts += wheel("wr", -1.3, sgn * 1.035, sgn, tyre, alu, trim)
        parts += wheel("wri", -1.3, sgn * 0.735, sgn, tyre, alu, trim, dual_inner=True)
    for ax in (2.9, -1.3):
        parts.append(cyl("axle", (ax, -0.75, 0.5), (ax, 0.75, 0.5), 0.07, trim, verts=10))
    return finish("sat_truck", palette_safety(parts), source="procedural (Blender, props_street_veh.py)", licence="n/a (procedural)",
                  notes="outside-broadcast satellite truck: European cab-over cab (2 axles, rear twin tyres), white box "
                        "body with burgundy / graphite stripe, equipment lockers, curb-side (-y) crew door + steps, "
                        "street-side roller shutter, rear doors + ladder, roof walkway / rails / AC units, 1.8 m uplink "
                        "dish on an az-el positioner (dish plane 30 deg, facing +x), own model (no download). Nose +x. "
                        "CarBody_Paint / Light_Lamp colours come from 2 x 2 palette textures (64 px).",
                  tri_budget=150000)


PROPS = {"coach": p_coach, "sat_truck": p_sat_truck}

if __name__ == "__main__":
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    names = list(PROPS) if (not argv or argv == ["all"]) else argv
    for n in names:
        PROPS[n]()
