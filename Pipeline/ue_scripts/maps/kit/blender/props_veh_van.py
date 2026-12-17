# W14 KIT props: procedural European vans (fictional, unbranded) -> SM_Prop_<name>.glb
#   blender -b --factory-startup --python props_veh_van.py -- van van_police van_isd
# Vehicle frame: nose +X, length along X, wheels on z = 0, centred. Body = side silhouette (XZ polygon) extruded across Y,
# big-radius bevel, wheel-arch pockets (boolean), tumblehome deform above the belt line. Flush glazing / lamps / trims are
# separate panels deformed with the same function. Materials: 6 destruction-class materials; per-part colours live in
# per-class palette textures (8x8 cells, Closest filtering), so liveries need no extra materials.
import bpy, bmesh, math, os, sys
import numpy as np
from mathutils import Vector, Matrix
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import props_lib as L

CLS = ["CarBody_Paint", "Glass_Window", "Tyre_Rubber", "Steel_Wheel", "Light_Lamp", "Plastic_Trim"]
BODY, GLASS, TYRE, WHEEL, LIGHT, TRIM = range(6)
PARTS = []     # (object, class, srgb colour, rough, metal)


def P(ob, c, col, rough=0.5, metal=0.0):
    PARTS.append((ob, c, tuple(col), rough, metal))
    return ob


def tag(ob):
    """marks an object for the body deform"""
    ob["deform"] = 1
    return ob


def prism_xz(name, poly, y0, y1):
    bm = bmesh.new()
    a = [bm.verts.new((x, y0, z)) for (x, z) in poly]
    b = [bm.verts.new((x, y1, z)) for (x, z) in poly]
    n = len(poly)
    bm.faces.new(a); bm.faces.new(list(reversed(b)))
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((a[i], a[j], b[j], b[i]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me = bpy.data.meshes.new(name); bm.to_mesh(me); bm.free()
    return L.link(bpy.data.objects.new(name, me))


def rbox(name, x0, x1, y0, y1, z0, z1, bev=0.02, seg=3):
    ob = L.box(name, x0, x1, y0, y1, z0, z1, None, 0, 0)
    if bev > 0:
        L.bevel(ob, min(bev, 0.45 * min(x1 - x0, y1 - y0, z1 - z0)), seg, angle=40)
    return ob


def ring_lathe(name, prof, verts=40):
    """revolve a CLOSED (r, y) profile around the Y axis (tyre)"""
    bm = bmesh.new()
    rings = []
    for (r, y) in prof:
        rings.append([bm.verts.new((r * math.cos(2 * math.pi * i / verts), y, r * math.sin(2 * math.pi * i / verts))) for i in range(verts)])
    n = len(rings)
    for k in range(n):
        ra, rb = rings[k], rings[(k + 1) % n]
        for i in range(verts):
            j = (i + 1) % verts
            bm.faces.new((ra[i], ra[j], rb[j], rb[i]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me = bpy.data.meshes.new(name); bm.to_mesh(me); bm.free()
    ob = L.link(bpy.data.objects.new(name, me))
    for p in ob.data.polygons:
        p.use_smooth = True
    return ob


def disc_lathe(name, prof, verts=40):
    """revolve an open (r, y) profile around Y; r=0 ends are closed"""
    ob = L.lathe(name, [(r, y) for (r, y) in prof], None, verts)
    ob.data.transform(Matrix.Rotation(math.radians(-90), 4, "X"))
    return ob


def wheel(x, y, z, r, width, side, rim_col, hub_col):
    """tyre + steel rim at axle centre (x, y, z); side = +1 (left, +y) / -1 (right)"""
    s = side
    w2 = width / 2
    rr = r * 0.62                                  # rim radius
    tprof = [(rr, -w2 * 0.92), (r * 0.9, -w2), (r * 0.975, -w2 * 0.86), (r, -w2 * 0.55), (r, w2 * 0.55),
             (r * 0.975, w2 * 0.86), (r * 0.9, w2), (rr, w2 * 0.92), (rr * 0.98, 0.0)]
    t = ring_lathe("tyre", tprof, 48)
    t.location = (x, y, z)
    P(t, TYRE, (0.035, 0.035, 0.037), 0.88)
    # rim: dish with offset, outer face toward the outside (sign s)
    prof = [(0.0, s * w2 * 0.55), (rr * 0.22, s * w2 * 0.6), (rr * 0.3, s * w2 * 0.45), (rr * 0.78, s * w2 * 0.35),
            (rr * 0.85, s * w2 * 0.62), (rr * 1.0, s * w2 * 0.8), (rr * 1.02, s * w2 * 0.9), (rr * 1.02, -s * w2 * 0.85),
            (0.0, -s * w2 * 0.85)]
    rim = disc_lathe("rim", prof, 40)
    rim.location = (x, y, z)
    P(rim, WHEEL, rim_col, 0.45, 0.9)
    hub = L.cyl("hub", (x, y + s * w2 * 0.5, z), (x, y + s * w2 * 0.68, z), rr * 0.26, None, r1=rr * 0.2, verts=24)
    P(hub, WHEEL, hub_col, 0.35, 0.9)
    for k in range(6):                              # ventilation holes as dark plugs
        a = 2 * math.pi * k / 6
        px, pz = x + math.cos(a) * rr * 0.55, z + math.sin(a) * rr * 0.55
        h = L.cyl("hole", (px, y + s * w2 * 0.38, pz), (px, y + s * w2 * 0.43, pz), rr * 0.1, None, verts=12)
        P(h, TRIM, (0.02, 0.02, 0.02), 0.8)
    for k in range(5):
        a = 2 * math.pi * k / 5 + 0.3
        px, pz = x + math.cos(a) * rr * 0.17, z + math.sin(a) * rr * 0.17
        b = L.cyl("nut", (px, y + s * w2 * 0.6, pz), (px, y + s * w2 * 0.66, pz), 0.012, None, verts=6)
        P(b, WHEEL, (0.6, 0.6, 0.6), 0.3, 1.0)


def build_van(name, spec):
    L.reset()
    PARTS.clear()
    Lg, W, H = spec["L"], spec["W"], spec["H"]
    w2 = W / 2
    z0 = 0.40                                       # body bottom
    zt = spec["roof"]                               # roof top
    belt = spec["belt"]                             # window bottom line
    xa_f, xa_r = Lg - spec["fo"], spec["ro"]        # axle x
    wr = spec["wheel_r"]
    body_col = spec["body"]
    # ---------------------------------------------------------------- body shell
    xh = Lg - spec["cab"]                           # roof front edge (start of header slope)
    sil = [(0.0, z0 + 0.06), (0.0, zt - 0.02), (0.02, zt), (xh, zt)]
    if spec.get("high_roof"):
        sil += [(xh + 0.32, zt - 0.30)]             # sloped high-roof front
        xws_top = xh + 0.36; zws_top = zt - 0.34
    else:
        xws_top = xh + 0.06; zws_top = zt - 0.04
    xcowl, zcowl = Lg - 0.88, 1.22                  # windscreen base
    sil += [(xws_top, zws_top), (xcowl, zcowl), (Lg - 0.12, 1.02), (Lg, 0.80), (Lg, z0 + 0.10), (Lg - 0.08, z0)]
    sil += [(0.06, z0)]
    body = prism_xz("body", sil, -w2, w2)
    md = body.modifiers.new("bev", "BEVEL"); md.width = spec.get("edge_r", 0.17); md.segments = 7; md.limit_method = "ANGLE"
    md.angle_limit = math.radians(20); md.harden_normals = False
    L.apply_mods(body)
    # wheel-arch pockets (from both sides), cutter faces get the trim material via colour pass below
    cutters = []
    for xa in (xa_f, xa_r):
        for s in (1, -1):
            c = L.cyl("arch", (xa, s * (w2 + 0.1), wr + 0.03), (xa, s * (w2 - 0.32), wr + 0.03), wr + 0.07, None, verts=40)
            cutters.append(c)
    for c in cutters:
        b = body.modifiers.new("arch", "BOOLEAN"); b.operation = "DIFFERENCE"; b.object = c; b.solver = "EXACT"
        L.apply_mods(body)
        bpy.data.objects.remove(c, do_unlink=True)
    # move pocket faces into their own object (liner)
    liner = body.copy(); liner.data = body.data.copy(); L.link(liner)
    keep_ids = set()
    bm = bmesh.new(); bm.from_mesh(body.data)
    bm.faces.ensure_lookup_table()
    def is_pocket(f):
        c = f.calc_center_median()
        return abs(f.normal.y) < 0.9 and abs(c.y) > w2 - 0.34 and min((c - Vector((xa, 0, wr + 0.03))).xz.length for xa in (xa_f, xa_r)) < wr + 0.1
    bmesh.ops.delete(bm, geom=[f for f in bm.faces if is_pocket(f)], context="FACES")
    bm.to_mesh(body.data); bm.free()
    bm = bmesh.new(); bm.from_mesh(liner.data)
    bmesh.ops.delete(bm, geom=[f for f in bm.faces if not is_pocket(f)], context="FACES")
    bm.to_mesh(liner.data); bm.free()
    P(tag(body), BODY, body_col, 0.3, 0.0)
    P(tag(liner), TRIM, (0.025, 0.025, 0.025), 0.9)
    L.smooth(body, 28)
    # ---------------------------------------------------------------- glazing (flush panels, slightly proud of the body)
    gcol = (0.02, 0.025, 0.03)
    eps = 0.006
    # windscreen: quad on the raked plane between cowl and header, inset at the A-pillars
    d = Vector((xws_top - xcowl, 0, zws_top - zcowl)); n = Vector((d.z, 0, -d.x)).normalized()   # outward normal (+x,+z)
    if n.x < 0:
        n = -n
    a0 = Vector((xcowl, 0, zcowl)) + d * 0.06; a1 = Vector((xcowl, 0, zcowl)) + d * 0.93
    ws = prism_xz("ws", [(a0.x + n.x * eps, a0.z + n.z * eps), (a1.x + n.x * eps, a1.z + n.z * eps),
                         (a1.x + n.x * (eps + 0.012), a1.z + n.z * (eps + 0.012)), (a0.x + n.x * (eps + 0.012), a0.z + n.z * (eps + 0.012))],
                  -w2 + 0.1, w2 - 0.1)
    P(tag(ws), GLASS, gcol, 0.05)
    # black ceramic border band behind the windscreen edges (reads as frit)
    fr = prism_xz("wsframe", [(a0.x + n.x * 0.002 - d.x * 0.03, a0.z + n.z * 0.002 - d.z * 0.03), (a1.x + n.x * 0.002 + d.x * 0.04, a1.z + n.z * 0.002 + d.z * 0.04),
                              (a1.x + n.x * 0.0065 + d.x * 0.04, a1.z + n.z * 0.0065 + d.z * 0.04), (a0.x + n.x * 0.0065 - d.x * 0.03, a0.z + n.z * 0.0065 - d.z * 0.03)],
                  -w2 + 0.06, w2 - 0.06)
    P(tag(fr), TRIM, (0.02, 0.02, 0.02), 0.6)
    # side windows per side
    def side_panel(name, poly, side, cls, col, rough=0.05, proud=eps, thick=0.008):
        y0 = side * (w2 + proud); y1 = side * (w2 + proud + thick)
        ob = prism_xz(name, poly, min(y0, y1), max(y0, y1))
        return P(tag(ob), cls, col, rough)
    zwt = zt - 0.22 if not spec.get("high_roof") else zt - 0.48    # side window top
    for s in (1, -1):
        # cab door window, front edge follows the A-pillar
        def on_ws(z):
            t = (z - zcowl) / (zws_top - zcowl)
            return xcowl + t * (xws_top - xcowl)
        zb = belt
        cab_poly = [(xh - 0.02 + 0.06, zb), (on_ws(zb) - 0.09, zb), (on_ws(zwt) - 0.07, zwt), (xh + 0.06, zwt)]
        # door frame (black) slightly larger than glass
        fr_poly = [(cab_poly[0][0] - 0.035, zb - 0.035), (cab_poly[1][0] + 0.045, zb - 0.035), (cab_poly[2][0] + 0.035, zwt + 0.03), (cab_poly[3][0] - 0.035, zwt + 0.03)]
        side_panel("cabfr", fr_poly, s, TRIM, (0.02, 0.02, 0.02), 0.6, 0.002, 0.005)
        side_panel("cabwin", cab_poly, s, GLASS, gcol)
        # rear side windows
        for (wx0, wx1) in spec["side_windows"]:
            poly = [(wx0, belt + 0.02), (wx1, belt + 0.02), (wx1, zwt), (wx0, zwt)]
            frp = [(wx0 - 0.035, belt - 0.015), (wx1 + 0.035, belt - 0.015), (wx1 + 0.035, zwt + 0.03), (wx0 - 0.035, zwt + 0.03)]
            side_panel("sfr", frp, s, TRIM, (0.02, 0.02, 0.02), 0.6, 0.002, 0.005)
            side_panel("swin", poly, s, GLASS, gcol)
        # door seams: front door rear edge, sliding door (right side only = -y), rear-side panel
        seam = (0.02, 0.02, 0.02)
        for sx in [xh - 0.05] + ([xh - 0.12 - spec["slide"], xh - 0.12] if s < 0 else []):
            side_panel("seam", [(sx - 0.006, z0 + 0.12), (sx + 0.006, z0 + 0.12), (sx + 0.006, zwt + 0.05), (sx - 0.006, zwt + 0.05)], s, TRIM, seam, 0.7, 0.001, 0.003)
        if s < 0:   # sliding-door rail cover
            side_panel("rail", [(0.25, belt - 0.05), (xh - 0.14 - spec["slide"], belt - 0.05), (xh - 0.14 - spec["slide"], belt - 0.01), (0.25, belt - 0.01)], s, TRIM, (0.03, 0.03, 0.03), 0.5, 0.001, 0.012)
        # rubbing strip along the lower side
        for (rx0, rx1) in ((0.08, xa_r - wr - 0.12), (xa_r + wr + 0.12, xa_f - wr - 0.12), (xa_f + wr + 0.12, Lg - 0.18)):
            side_panel("rub", [(rx0, 0.58), (rx1, 0.58), (rx1, 0.70), (rx0, 0.70)], s, TRIM, (0.035, 0.035, 0.035), 0.75, 0.0, 0.022)
        # handles
        for hx in [xh - 0.32] + ([xh - 0.2 - spec["slide"] + 0.12] if s < 0 else []):
            side_panel("handle", [(hx, belt - 0.13), (hx + 0.17, belt - 0.13), (hx + 0.17, belt - 0.09), (hx, belt - 0.09)], s, TRIM, (0.04, 0.04, 0.04), 0.4, 0.0, 0.025)
        # side indicator (amber) behind the front arch
        side_panel("ind", [(xa_f - wr - 0.25, 0.86), (xa_f - wr - 0.17, 0.86), (xa_f - wr - 0.17, 0.9), (xa_f - wr - 0.25, 0.9)], s, LIGHT, (1.0, 0.55, 0.08), 0.2, 0.0, 0.01)
        # livery bands
        for (lz0, lz1, lcol) in spec.get("bands", []):
            for (bx0, bx1) in ((0.02, xa_r - wr - 0.1), (xa_r + wr + 0.1, xa_f - wr - 0.1), (xa_f + wr + 0.1, Lg - 0.25)):
                side_panel("band", [(bx0, lz0), (bx1, lz0), (bx1, lz1), (bx0, lz1)], s, BODY, lcol, 0.3, 0.0005, 0.003)
    # rear: door split, windows, tail lights
    def rear_panel(name, y0, y1, z0_, z1_, cls, col, rough=0.3, proud=0.003, thick=0.008):
        ob = rbox(name, -proud - thick, -proud, y0, y1, z0_, z1_, bev=min(0.01, thick * 0.4), seg=2)
        return P(tag(ob), cls, col, rough)
    if spec.get("rear_windows", True):
        for s in (1, -1):
            rear_panel("rfr", min(s * 0.06, s * (w2 - 0.2)), max(s * 0.06, s * (w2 - 0.2)), belt + 0.08, zwt + 0.02, TRIM, (0.02, 0.02, 0.02), 0.6, 0.001, 0.005)
            rear_panel("rwin", min(s * 0.09, s * (w2 - 0.23)), max(s * 0.09, s * (w2 - 0.23)), belt + 0.11, zwt - 0.01, GLASS, gcol, 0.05)
    rear_panel("split", -0.006, 0.006, z0 + 0.15, zt - 0.08, TRIM, (0.02, 0.02, 0.02), 0.6, 0.001, 0.004)
    for s in (1, -1):
        rear_panel("tail", min(s * (w2 - 0.13), s * (w2 + 0.0)), max(s * (w2 - 0.13), s * (w2 + 0.0)), 0.62, 1.32, LIGHT, (0.75, 0.03, 0.02), 0.15, 0.0, 0.03)
        rear_panel("tailw", min(s * (w2 - 0.12), s * (w2 + 0.0)), max(s * (w2 - 0.12), s * (w2 + 0.0)), 0.98, 1.06, LIGHT, (0.95, 0.95, 0.92), 0.15, 0.031, 0.004)
        rear_panel("handle_r", min(s * 0.12, s * 0.3), max(s * 0.12, s * 0.3), belt - 0.12, belt - 0.08, TRIM, (0.04, 0.04, 0.04), 0.4, 0.0, 0.025)
    # rear bumper with step
    rb = rbox("rbump", -0.12, 0.25, -w2 + 0.02, w2 - 0.02, 0.28, 0.55, 0.04, 3)
    P(tag(rb), TRIM, spec.get("bumper", (0.035, 0.035, 0.037)), 0.7)
    rp = rbox("rplate", -0.125, -0.115, -0.26, 0.26, 0.58, 0.69, 0.004, 2)     # plate on the rear door
    rp.location.x -= 0.0
    P(rp, TRIM, (0.85, 0.85, 0.82), 0.4)
    # ---------------------------------------------------------------- front: bumper, grille, lamps, plate
    fb = rbox("fbump", Lg - 0.25, Lg + 0.07, -w2 + 0.01, w2 - 0.01, 0.26, 0.6, 0.05, 3)
    P(tag(fb), TRIM, spec.get("bumper", (0.035, 0.035, 0.037)), 0.7)
    gr = rbox("grille", Lg - 0.02, Lg + 0.012, -0.55, 0.55, 0.62, 0.9, 0.012, 2)
    P(tag(gr), TRIM, (0.015, 0.015, 0.015), 0.5)
    for k in range(3):
        sl = rbox("slat", Lg + 0.01, Lg + 0.025, -0.53, 0.53, 0.66 + k * 0.08, 0.675 + k * 0.08, 0.004, 2)
        P(tag(sl), TRIM, spec.get("slat", (0.05, 0.05, 0.05)), 0.4, 0.0)
    fp = rbox("fplate", Lg + 0.07, Lg + 0.08, -0.26, 0.26, 0.36, 0.47, 0.004, 2)
    P(tag(fp), TRIM, (0.85, 0.85, 0.82), 0.4)
    for s in (1, -1):
        # headlight: angled block wrapping the front corner
        hl = prism_xz("hl", [(Lg - 0.26, 0.86), (Lg - 0.02, 0.9), (Lg + 0.0, 0.98), (Lg - 0.24, 1.0)], min(s * 0.58, s * (w2 - 0.02)), max(s * 0.58, s * (w2 - 0.02)))
        L.bevel(hl, 0.015, 2)
        P(tag(hl), LIGHT, (0.3, 0.32, 0.36), 0.04)
        for k2, yy in enumerate((w2 - 0.17, w2 - 0.36)):
            refl = L.cyl("refl", (Lg - 0.004 - 0.02 * k2, s * yy, 0.935), (Lg + 0.008 - 0.02 * k2, s * yy, 0.935), 0.048, None, verts=24)
            P(tag(refl), LIGHT, (0.97, 0.97, 1.0), 0.05)
            rim_ = L.cyl("reflrim", (Lg - 0.006 - 0.02 * k2, s * yy, 0.935), (Lg + 0.004 - 0.02 * k2, s * yy, 0.935), 0.062, None, verts=24)
            P(tag(rim_), WHEEL, (0.75, 0.76, 0.78), 0.15, 1.0)
        drl = L.tube("drlstrip", [(Lg - 0.24, s * (w2 - 0.03), 0.885), (Lg - 0.06, s * (w2 - 0.06), 0.89), (Lg + 0.0, s * (w2 - 0.48), 0.895)], 0.008, None, verts=8)
        P(tag(drl), LIGHT, (1.0, 1.0, 0.98), 0.05)
        di = rbox("drl", Lg - 0.03, Lg + 0.005, min(s * 0.6, s * (w2 - 0.08)), max(s * 0.6, s * (w2 - 0.08)), 0.885, 0.9, 0.003, 1)
        P(tag(di), LIGHT, (1.0, 0.62, 0.1), 0.2)
        fog = L.cyl("fog", (Lg + 0.04, s * (w2 - 0.25), 0.4), (Lg + 0.075, s * (w2 - 0.25), 0.4), 0.05, None, verts=20)
        P(tag(fog), LIGHT, (0.9, 0.9, 0.88), 0.1)
        # mirror: arm + housing + glass
        mx = xcowl - 0.02
        arm = L.cyl("marm", (mx, s * (w2 - 0.02), 1.25), (mx - 0.04, s * (w2 + 0.08), 1.32), 0.018, None, verts=10)
        P(arm, TRIM, (0.03, 0.03, 0.03), 0.5)
        mh = rbox("mhouse", mx - 0.1, mx + 0.03, min(s * (w2 + 0.05), s * (w2 + 0.16)), max(s * (w2 + 0.05), s * (w2 + 0.16)), 1.15, 1.5, 0.03, 3)
        P(mh, TRIM if not spec.get("mirror_body") else BODY, spec["mirror_col"], 0.45)
        mg = rbox("mglass", mx - 0.105, mx - 0.1, min(s * (w2 + 0.06), s * (w2 + 0.15)), max(s * (w2 + 0.06), s * (w2 + 0.15)), 1.17, 1.48, 0.002, 1)
        P(mg, WHEEL, (0.8, 0.82, 0.85), 0.02, 1.0)
        # wiper
        wp = L.cyl("wiper", (xcowl + 0.03, s * 0.05, zcowl + 0.03), (xcowl - 0.12, s * 0.62, zcowl + 0.22), 0.009, None, verts=6)
        P(tag(wp), TRIM, (0.02, 0.02, 0.02), 0.6)
    # ---------------------------------------------------------------- roof light bar / roof details
    if spec.get("lightbar"):
        lx = xh - 0.25 if spec.get("high_roof") else xh - 0.35
        base = rbox("lb_base", lx - 0.16, lx + 0.16, -0.62, 0.62, zt - 0.01, zt + 0.05, 0.02, 2)
        P(base, TRIM, (0.03, 0.03, 0.03), 0.5)
        for k, s in enumerate((1, -1)):
            lens = rbox("lb_lens", lx - 0.14, lx + 0.14, min(s * 0.03, s * 0.6), max(s * 0.03, s * 0.6), zt + 0.05, zt + 0.13, 0.03, 3)
            P(lens, LIGHT, spec["lightbar"], 0.1)
        cen = rbox("lb_c", lx - 0.13, lx + 0.13, -0.03, 0.03, zt + 0.05, zt + 0.12, 0.01, 2)
        P(cen, TRIM, (0.05, 0.05, 0.05), 0.4)
        if spec.get("grille_strobes"):
            for s in (1, -1):
                g = rbox("strobe", Lg + 0.012, Lg + 0.03, min(s * 0.3, s * 0.45), max(s * 0.3, s * 0.45), 0.7, 0.74, 0.004, 1)
                P(g, LIGHT, spec["lightbar"], 0.1)
                rr_ = rear_panel("rstrobe", min(s * (w2 - 0.2), s * (w2 - 0.05)), max(s * (w2 - 0.2), s * (w2 - 0.05)), zt - 0.2, zt - 0.14, LIGHT, spec["lightbar"], 0.1, 0.0, 0.02)
    if spec.get("roof_rails"):
        for s in (1, -1):
            rr2 = rbox("rail", 0.3, xh - 0.2, min(s * (w2 - 0.2), s * (w2 - 0.14)), max(s * (w2 - 0.2), s * (w2 - 0.14)), zt - 0.01, zt + 0.04, 0.01, 2)
            P(rr2, TRIM, (0.04, 0.04, 0.04), 0.5)
    # third brake light / antenna
    tb = rbox("cbl", -0.02, 0.0, -0.18, 0.18, zt - 0.1, zt - 0.06, 0.004, 1)
    P(tb, LIGHT, (0.75, 0.03, 0.02), 0.15)
    ant = L.cyl("ant", (xh - 0.6, 0.0, zt), (xh - 0.75, 0.0, zt + 0.07), 0.012, None, r1=0.006, verts=8)
    P(ant, TRIM, (0.02, 0.02, 0.02), 0.5)
    # arch flares (black plastic arcs proud of the side)
    for xa in (xa_f, xa_r):
        for s in (1, -1):
            pts = [(xa + math.cos(math.radians(a)) * (wr + 0.11), s * (w2 + 0.012), wr + 0.03 + math.sin(math.radians(a)) * (wr + 0.11))
                   for a in range(-8, 189, 8)]
            fl = L.tube("flare", pts, 0.04, None, verts=10)
            fl.data.transform(Matrix.Diagonal((1, 0.6, 1, 1)) if False else Matrix.Identity(4))
            P(fl, TRIM, spec.get("flare", (0.03, 0.03, 0.032)), 0.75)
    # step under the sliding door (right side, -y)
    stp = rbox("step", xh - 0.12 - spec["slide"], xh - 0.16, -w2 - 0.02, -w2 + 0.22, 0.3, 0.38, 0.02, 2)
    P(stp, TRIM, (0.03, 0.03, 0.03), 0.8)
    # hood / bonnet seam and cowl panel
    for s in (1, -1):
        hs = L.tube("hoodseam", [(xcowl + 0.06, s * (w2 - 0.12), zcowl - 0.04), (Lg - 0.16, s * (w2 - 0.1), 1.0)], 0.005, None, verts=6)
        P(tag(hs), TRIM, (0.02, 0.02, 0.02), 0.7)
    cw = rbox("cowl", xcowl - 0.05, xcowl + 0.06, -w2 + 0.15, w2 - 0.15, zcowl - 0.05, zcowl + 0.01, 0.01, 2)
    P(tag(cw), TRIM, (0.02, 0.02, 0.02), 0.7)
    if spec.get("high_roof"):
        for k in range(5):
            rx = 0.4 + k * (xh - 0.8) / 4
            rib = rbox("rib", rx - 0.05, rx + 0.05, -w2 + 0.25, w2 - 0.25, zt - 0.02, zt + 0.015, 0.012, 2)
            P(rib, BODY, spec["body"], 0.3)
    # ---------------------------------------------------------------- underbody + wheels
    ub = rbox("under", 0.25, Lg - 0.3, -w2 + 0.15, w2 - 0.15, 0.22, z0 + 0.02, 0.02, 1)
    P(ub, TRIM, (0.02, 0.02, 0.02), 0.9)
    for xa in (xa_f, xa_r):
        for s in (1, -1):
            wheel(xa, s * (w2 - 0.14), wr, wr, spec["tyre_w"], s, spec["rim"], spec.get("hubcap", (0.55, 0.55, 0.56)))
    # ---------------------------------------------------------------- deform (tumblehome above belt, slight side bow)
    bpy.context.view_layer.update()
    for ob, c, col, r, m in PARTS:
        L.apply_mods(ob); L.apply_tf(ob)
    xs = [0.05 + 0.2 * i for i in range(int(Lg / 0.2) + 1)]
    zs = [0.46 + 0.07 * i for i in range(int((zt - 0.5) / 0.07) + 1)]
    for ob, c, col, r, m in PARTS:
        if not ob.get("deform"):
            continue
        bm = bmesh.new(); bm.from_mesh(ob.data)
        for x in xs:
            g = bm.verts[:] + bm.edges[:] + bm.faces[:]
            bmesh.ops.bisect_plane(bm, geom=g, plane_co=(x, 0, 0), plane_no=(1, 0, 0))
        for z in zs:
            g = bm.verts[:] + bm.edges[:] + bm.faces[:]
            bmesh.ops.bisect_plane(bm, geom=g, plane_co=(0, 0, z), plane_no=(0, 0, 1))
        bm.to_mesh(ob.data); bm.free()
    for ob, c, col, r, m in PARTS:
        if not ob.get("deform"):
            continue
        for v in ob.data.vertices:
            z = v.co.z; x = v.co.x
            k = 1.0
            # side bow in plan, shoulder line under the belt, sheet-metal flares round the arches
            k += 0.010 * math.sin(math.pi * min(1.0, max(0.0, x / Lg)))
            k += 0.007 * math.exp(-((z - (belt - 0.08)) / 0.045) ** 2)
            for xa in (xa_f, xa_r):
                dd = math.hypot(x - xa, z - (wr + 0.03))
                if wr + 0.06 < dd < wr + 0.3 and z > 0.25:
                    k += 0.014 * (1.0 - (dd - (wr + 0.06)) / 0.24) ** 1.5
            v.co.y *= k
            if z > belt:
                t = min(1.0, (z - belt) / (zt - belt))
                v.co.y *= 1.0 - spec["tumble"] * (t ** 1.3)
            # plan-view rounding of the nose (curved windscreen / front corners) and a softer tail
            xf = (v.co.x - (xcowl - 0.5)) / (Lg + 0.1 - (xcowl - 0.5))
            if xf > 0:
                v.co.y *= 1.0 - 0.075 * min(1.0, xf) ** 2
            xr = (0.35 - v.co.x) / 0.45
            if xr > 0:
                v.co.y *= 1.0 - 0.025 * min(1.0, xr) ** 2
    # mirror/side parts not tagged sit outside; keep
    return finish_palette(name, spec)


def finish_palette(name, spec):
    G, CP = 8, 32
    cells = {c: [] for c in range(6)}
    assign = []
    for ob, c, col, r, m in PARTS:
        key = (tuple(round(x, 3) for x in col), round(r, 2), round(m, 2))
        if key not in cells[c]:
            cells[c].append(key)
        assign.append((ob, c, cells[c].index(key)))
    mats = []
    for c in range(6):
        m = bpy.data.materials.new(CLS[c])
        try:
            m.use_nodes = True
        except Exception:
            pass
        nt = m.node_tree; b = nt.nodes.get("Principled BSDF")
        if c == GLASS:
            b.inputs["Base Color"].default_value = (0.01, 0.012, 0.015, 1)
            b.inputs["Roughness"].default_value = 0.04
            b.inputs["Alpha"].default_value = spec.get("glass_alpha", 0.45)
            try:
                m.surface_render_method = "BLENDED"
            except Exception:
                pass
            mats.append(m); continue
        ci = np.zeros((G * CP, G * CP, 4), dtype=np.float32); ci[..., 3] = 1
        oi = np.zeros((G * CP, G * CP, 4), dtype=np.float32); oi[..., 3] = 1
        for k, (col, r, mt) in enumerate(cells[c][:G * G]):
            cx, cy = k % G, k // G
            ci[cy * CP:(cy + 1) * CP, cx * CP:(cx + 1) * CP, :3] = col
            oi[cy * CP:(cy + 1) * CP, cx * CP:(cx + 1) * CP, :3] = (1.0, r, mt)
        im = bpy.data.images.new(CLS[c] + "_pal", G * CP, G * CP); im.pixels.foreach_set(ci.ravel()); im.update(); im.pack()
        om = bpy.data.images.new(CLS[c] + "_orm", G * CP, G * CP); om.colorspace_settings.name = "Non-Color"
        om.pixels.foreach_set(oi.ravel()); om.update(); om.pack()
        tn = nt.nodes.new("ShaderNodeTexImage"); tn.image = im; tn.interpolation = "Closest"
        nt.links.new(tn.outputs["Color"], b.inputs["Base Color"])
        on = nt.nodes.new("ShaderNodeTexImage"); on.image = om; on.interpolation = "Closest"
        sp = nt.nodes.new("ShaderNodeSeparateColor"); nt.links.new(on.outputs["Color"], sp.inputs["Color"])
        nt.links.new(sp.outputs["Green"], b.inputs["Roughness"]); nt.links.new(sp.outputs["Blue"], b.inputs["Metallic"])
        if c == LIGHT:
            nt.links.new(tn.outputs["Color"], b.inputs["Emission Color"]); b.inputs["Emission Strength"].default_value = 0.8
        if c == BODY:
            try:
                b.inputs["Coat Weight"].default_value = 0.6; b.inputs["Coat Roughness"].default_value = 0.05
            except Exception:
                pass
        mats.append(m)
    objs = []
    for ob, c, k in assign:
        me = ob.data
        while me.uv_layers:
            me.uv_layers.remove(me.uv_layers[0])
        uv = me.uv_layers.new(name="UVMap")
        u, v = ((k % G) + 0.5) / G, ((k // G) + 0.5) / G
        uv.data.foreach_set("uv", np.tile(np.array([u, v], dtype=np.float32), len(me.loops)))
        me.materials.clear()
        for m in mats:
            me.materials.append(m)
        me.polygons.foreach_set("material_index", np.full(len(me.polygons), c, dtype=np.int32))
        objs.append(ob)
    return L.finish(name, objs, source="procedural", licence="n/a (procedural)", author="",
                    notes=spec["notes"], uv=False, tri_budget=150000)


SPECS = {
    "van": dict(L=5.3, W=1.92, H=2.3, roof=2.22, belt=1.12, fo=0.98, ro=1.2, cab=1.62, wheel_r=0.34, tyre_w=0.21,
                tumble=0.06, body=(0.86, 0.87, 0.86), rim=(0.08, 0.08, 0.085), hubcap=(0.6, 0.6, 0.62),
                side_windows=[], slide=1.15, mirror_col=(0.03, 0.03, 0.03), roof_rails=True,
                notes="procedural compact panel van, white, unbranded; nose +X; sliding door on the right (-Y) side; "
                      "per-part colours in palette textures (Closest filtering)"),
    "van_police": dict(L=5.9, W=2.02, H=2.7, roof=2.56, belt=1.14, fo=1.0, ro=1.24, cab=1.95, wheel_r=0.36, tyre_w=0.22,
                       high_roof=True, tumble=0.07, body=(0.92, 0.92, 0.9), rim=(0.6, 0.61, 0.62),
                       side_windows=[(2.55, 3.55), (0.35, 1.45)], slide=1.25, mirror_col=(0.03, 0.03, 0.03),
                       bands=[(0.78, 1.0, (0.05, 0.16, 0.42)), (1.0, 1.04, (0.95, 0.75, 0.05)), (0.74, 0.78, (0.95, 0.75, 0.05))],
                       lightbar=(0.1, 0.35, 1.0), grille_strobes=True, glass_alpha=0.6,
                       notes="procedural high-roof municipal police van: white, generic blue band with yellow pinstripes "
                             "(no text/crest), blue roof light bar (Light_ lenses) + grille/rear strobes; nose +X; "
                             "per-part colours in palette textures (Closest filtering)"),
    "van_isd": dict(L=5.9, W=2.02, H=2.7, roof=2.56, belt=1.14, fo=1.0, ro=1.24, cab=1.95, wheel_r=0.36, tyre_w=0.22,
                    high_roof=True, tumble=0.07, body=(0.02, 0.02, 0.022), rim=(0.03, 0.03, 0.03), hubcap=(0.05, 0.05, 0.05),
                    side_windows=[(2.55, 3.55), (0.35, 1.45)], slide=1.25, mirror_col=(0.02, 0.02, 0.022), mirror_body=True,
                    bumper=(0.02, 0.02, 0.022), slat=(0.02, 0.02, 0.02),
                    lightbar=(0.1, 0.35, 1.0), grille_strobes=True, glass_alpha=0.85,
                    notes="procedural high-roof black ISD van, blacked-out glass, low blue roof light bar + grille/rear "
                          "strobes (Light_), black steel wheels, unbranded; nose +X; palette textures (Closest filtering)"),
}

if __name__ == "__main__":
    for nm in sys.argv[sys.argv.index("--") + 1:]:
        build_van(nm, SPECS[nm])
