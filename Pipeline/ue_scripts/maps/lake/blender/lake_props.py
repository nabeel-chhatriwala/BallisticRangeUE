# W14 LAKE props: land / park props (mower, caravan, tents, flag + pole, promenade railing, park fountain, buoy).
# Metres, Z up, length / nose along +X. Generic designs only: no brands, lettering or insignia.
import bpy, bmesh, math
from mathutils import Vector, Matrix, Euler
import lake_props_lib as L

TAU = L.TAU
RX90 = Matrix.Rotation(math.pi / 2, 4, "X")


def lin(a, b, n):
    return [a + (b - a) * i / (n - 1) for i in range(n)]


def wheel(pref, c, r_out, width, r_rim, tyre_slot, rim_slot, verts=32):
    """tyre (closed ring section) + rim disc, axis along Y, centre c"""
    w = width / 2
    prof = [(r_rim * 0.98, -w * 0.82), (r_out - 0.03, -w), (r_out - 0.008, -w * 0.9), (r_out, -w * 0.6),
            (r_out, w * 0.6), (r_out - 0.008, w * 0.9), (r_out - 0.03, w), (r_rim * 0.98, w * 0.82)]
    M = Matrix.Translation(Vector(c)) @ RX90
    tyre = L.lathe(pref + "tyre", prof, tyre_slot, verts=verts, closed=True, caps=False, sm=50, M=M)
    rim = L.lathe(pref + "rim", [(0, -w * 0.7), (r_rim, -w * 0.7), (r_rim, w * 0.7), (r_rim * 0.45, w * 0.78),
                                 (0, w * 0.6)], rim_slot, verts=max(16, verts // 2), sm=40, M=M)
    return [tyre, rim]


# ================================================================================================ mower
def mower():
    L.reset()
    RED, SEAT, TY, DK = ("Lake_Mower_Steel_Paint_Red", "Lake_Mower_Seat_Plastic", "Lake_Mower_Tyre_Rubber",
                         "Lake_Mower_Steel_Deck")
    P = []
    for sd in (1, -1):
        P += wheel("rw", (-0.5, sd * 0.40, 0.23), 0.23, 0.20, 0.13, TY, DK)
        P += wheel("fw", (0.55, sd * 0.375, 0.16), 0.16, 0.14, 0.085, TY, DK)
    # cutting deck (rounded plan) + anti-scalp rollers
    plan = L.rrect(0.74, 0.92, 0.2, 5, cx=0.06)
    P.append(L.extrude("deck", plan, 0.06, 0.19, DK, plane="XY", bev=0.025, seg=3))
    P.append(L.extrude("deck_dome", L.rrect(0.5, 0.7, 0.18, 5, cx=0.04), 0.19, 0.235, DK, plane="XY", bev=0.02,
                       seg=2))
    for sd in (1, -1):
        P.append(L.cyl("roller", (0.42, sd * 0.43, 0.06), (0.42, sd * 0.47, 0.06), 0.045, DK, verts=12))
    # chassis, axle, bumper, hitch
    for sd in (1, -1):
        P.append(L.box2("rail", -0.78, 0.8, sd * 0.2 - 0.025, sd * 0.2 + 0.025, 0.2, 0.3, DK, bev=0.006))
    P.append(L.box2("f_axle", 0.52, 0.58, -0.34, 0.34, 0.13, 0.2, DK, bev=0.006))
    P.append(L.cyl("r_axle", (-0.5, -0.32, 0.23), (-0.5, 0.32, 0.23), 0.03, DK, verts=12))
    P.append(L.box2("bumper", 0.84, 0.92, -0.3, 0.3, 0.17, 0.27, DK, bev=0.02))
    P.append(L.box2("hitch", -0.9, -0.78, -0.08, 0.08, 0.2, 0.24, DK, bev=0.006))
    # hood with sloped nose, grille, lamps
    hood = [(-0.05, 0.28), (0.8, 0.28), (0.87, 0.36), (0.86, 0.5), (0.78, 0.6), (0.58, 0.67), (-0.05, 0.69)]
    P.append(L.extrude("hood", hood, -0.27, 0.27, RED, plane="XZ", bev=0.05, seg=3))
    P.append(L.panel("grille", L.rrect(0.36, 0.1, 0.03, 3), 0.02, DK,
                     M=L.frame_matrix((0.862, 0, 0.42), (0, 1, 0), (-0.05, 0, 1.0), None), bev=0.004))
    for sd in (1, -1):
        P.append(L.panel("lamp", L.rrect(0.09, 0.05, 0.02, 3), 0.015, SEAT,
                         M=L.frame_matrix((0.80, sd * 0.17, 0.585), (0, 1, 0), (-0.75, 0, 0.66), None), bev=0.003))
    # dash + steering column + wheel
    P.append(L.box2("dash", -0.1, 0.06, -0.2, 0.2, 0.6, 0.76, DK, bev=0.03, seg=3))
    c0, c1 = Vector((0.0, 0, 0.7)), Vector((-0.13, 0, 0.93))
    P.append(L.cyl("column", c0, c1, 0.025, DK, verts=12))
    wn = (c1 - c0).normalized()
    Mw = L.frame_matrix(c1 + wn * 0.015, (0, 1, 0), Vector((0, 1, 0)).cross(wn), wn)
    P.append(L.torus("sw", 0.16, 0.014, SEAT, M=Mw, verts=24, minor=8))
    for a in (math.pi / 2, math.pi / 2 + TAU / 3, math.pi / 2 + 2 * TAU / 3):
        d = Mw.to_3x3() @ Vector((math.cos(a) * 0.155, math.sin(a) * 0.155, 0))
        P.append(L.tube("spoke", [c1 + wn * 0.015, c1 + wn * 0.015 + d], 0.009, SEAT, verts=6))
    # rear body: centre tunnel, fenders over the rear wheels, seat deck, seat
    P.append(L.box2("tunnel", -0.86, -0.08, -0.22, 0.22, 0.25, 0.58, RED, bev=0.04, seg=3))
    for sd in (1, -1):
        M = Matrix.Translation((-0.5, sd * 0.40, 0.23)) @ RX90
        P.append(L.lathe("fender", [(0.255, -0.105), (0.29, -0.105), (0.29, 0.105), (0.255, 0.105)], RED, verts=18,
                         a0=math.radians(-15), a1=math.radians(195), closed=True, sm=40, M=M))
        P.append(L.box2("foot", -0.2, 0.36, sd * 0.36 - 0.1, sd * 0.36 + 0.1, 0.24, 0.28, SEAT, bev=0.01))
    P.append(L.box2("seat_deck", -0.86, -0.1, -0.5, 0.5, 0.52, 0.58, RED, bev=0.03, seg=3))
    P.append(L.box2("seat_base", -0.7, -0.36, -0.2, 0.2, 0.58, 0.63, DK, bev=0.01))
    P.append(L.box2("seat", -0.74, -0.3, -0.24, 0.24, 0.62, 0.73, SEAT, bev=0.05, seg=3))
    br = L.box("backrest", (0, 0, 0), (0.09, 0.44, 0.40), SEAT, bev=0.04, seg=3)
    L.xform(br, Matrix.Translation((-0.74, 0, 0.89)) @ Matrix.Rotation(math.radians(-12), 4, "Y"))
    P.append(br)
    P.append(L.tube("lever", [(-0.2, 0.3, 0.58), (-0.15, 0.34, 0.72)], 0.012, DK, verts=6))
    P.append(L.sphere("knob", (-0.15, 0.34, 0.73), 0.022, SEAT, verts=10, rings=6))
    return L.finish("Mower", P, "bottom centre of the bounds at the origin (tyres on z 0), nose toward +X",
                    notes="Generic ride-on lawn mower, red body, black seat + steering wheel, 4 tyres, dark cutting "
                          "deck between the wheels. One small asymmetric detail: the cutting-height lever + knob is on "
                          "Blender +Y (UE -Y). No branding.", ground=True)


# ================================================================================================ caravan
def window(pref, origin, xa, ya, w, h, r, frame_slot, glass="Lake_Glass_Window", border=0.035):
    M = L.frame_matrix(Vector(origin), xa, ya, None)
    fr = L.panel(pref + "frame", L.rrect(w + 2 * border, h + 2 * border, r + border, 4), 0.014, frame_slot, M=M,
                 inner=L.rrect(w, h, r, 4), bev=0.003)
    gl = L.panel(pref + "glass", L.rrect(w + 0.004, h + 0.004, r, 4), 0.009, glass, M=M)
    return [fr, gl]


def caravan():
    L.reset()
    CR, SG, GL, TY, FS = ("Lake_Caravan_Aluminium_Cream", "Lake_Caravan_Aluminium_Stripe", "Lake_Glass_Window",
                          "Lake_Tyre_Rubber", "Lake_Frame_Steel")
    yb = 1.15
    prof = L.rounded_poly([(-3.0, 0.42), (3.0, 0.42), (3.0, 1.15), (2.62, 2.55), (-3.0, 2.55)],
                          [0.05, 0.05, 0.25, 0.45, 0.35], seg=7)
    body = L.extrude("body", prof, -yb, yb, CR, plane="XZ", bev=0.07, seg=3)
    body.data.materials.append(L.mat(SG))
    # wheel-arch pockets in both sides
    for sd in (1, -1):
        cut = L.cyl("cut", (-0.3, sd * 0.86, 0.30), (-0.3, sd * 1.4, 0.30), 0.37, CR, verts=40)
        L.bool_diff(body, cut)
    # grey band + dark skirt (bisect, colour by height)
    bm = bmesh.new(); bm.from_mesh(body.data)
    for z in (0.56, 0.88, 1.05):
        geom = list(bm.verts) + list(bm.edges) + list(bm.faces)
        bmesh.ops.bisect_plane(bm, geom=geom, dist=1e-6, plane_co=(0, 0, z), plane_no=(0, 0, 1))
    uvl = bm.loops.layers.uv.active or bm.loops.layers.uv.new("UVMap")
    for f in bm.faces:
        zc = f.calc_center_median().z
        f.material_index = 1 if (zc < 0.56 or 0.88 < zc < 1.05) else 0
    L.bm_uv_box(bm, uvl, 0)
    L.bm_smooth(bm, 31)
    bm.to_mesh(body.data); bm.free()
    L.weighted_normals(body)
    P = [body]
    # windows: +Y side (offside), -Y side (door side), front (on the sloped panel), rear
    for (xc, w) in ((-2.25, 1.0), (-0.7, 0.6), (1.75, 1.2)):
        P += window("wp", (xc, yb - 0.004, 1.62), (-1, 0, 0), (0, 0, 1), w, 0.6, 0.08, SG)
    for (xc, w) in ((-2.55, 0.7), (0.55, 0.8), (1.95, 1.0)):
        P += window("wm", (xc, -yb + 0.004, 1.62), (1, 0, 0), (0, 0, 1), w, 0.6, 0.08, SG)
    t = 0.43
    a, b = Vector((3.0, 0, 1.15)), Vector((2.62, 0, 2.55))
    fo = a.lerp(b, t)
    up = (b - a).normalized()
    nrm = Vector((0, 1, 0)).cross(up)
    P += window("wf", fo - nrm * 0.004, (0, 1, 0), up, 1.8, 0.55, 0.1, SG)
    P += window("wr", (-3.0 + 0.004, 0, 1.68), (0, -1, 0), (0, 0, 1), 1.2, 0.5, 0.08, SG)
    # door (-Y side) with window, frame, handle, hinges, step
    dx, dw, dz0, dz1 = -1.6, 0.62, 0.5, 2.24
    Md = L.frame_matrix((dx, -yb + 0.002, (dz0 + dz1) / 2), (1, 0, 0), (0, 0, 1), None)
    P.append(L.panel("door", L.rrect(dw, dz1 - dz0, 0.06, 4), 0.016, CR, M=Md, bev=0.004))
    P.append(L.panel("door_frame", L.rrect(dw + 0.06, dz1 - dz0 + 0.06, 0.09, 4), 0.012, SG, M=Md,
                     inner=L.rrect(dw + 0.004, dz1 - dz0 + 0.004, 0.06, 4), bev=0.002))
    P += window("wd", (dx, -yb - 0.012, 1.9), (1, 0, 0), (0, 0, 1), 0.36, 0.42, 0.06, SG, border=0.025)
    P.append(L.box("handle", (dx + 0.22, -yb - 0.035, 1.3), (0.03, 0.04, 0.14), FS, bev=0.008))
    for zz in (0.75, 1.95):
        P.append(L.box("hinge", (dx - 0.325, -yb - 0.02, zz), (0.03, 0.025, 0.09), FS, bev=0.005))
    P.append(L.box2("step", dx - 0.25, dx + 0.25, -yb - 0.32, -yb + 0.02, 0.24, 0.28, FS, bev=0.008))
    for sx in (-0.2, 0.2):
        P.append(L.tube("step_leg", [(dx + sx, -yb - 0.28, 0.24), (dx + sx, -yb - 0.05, 0.42)], 0.012, FS, verts=6))
    # roof light, rear lamps, roof rails
    Mr = L.frame_matrix((0.2, 0, 2.55 - 0.004), (1, 0, 0), (0, 1, 0), None)
    P.append(L.panel("rooflight_frame", L.rrect(0.82, 0.62, 0.08, 4), 0.022, SG, M=Mr,
                     inner=L.rrect(0.66, 0.46, 0.06, 4), bev=0.004))
    P.append(L.panel("rooflight", L.rrect(0.68, 0.48, 0.06, 4), 0.054, GL, M=Mr, bev=0.02, seg=3))
    for sd in (1, -1):
        P.append(L.panel("rear_lamp", L.rrect(0.14, 0.32, 0.04, 3), 0.02, GL,
                         M=L.frame_matrix((-3.0 + 0.004, sd * 0.92, 0.78), (0, -1, 0), (0, 0, 1), None), bev=0.004))
        P.append(L.box2("roof_rail", -2.6, 2.2, sd * 0.95 - 0.02, sd * 0.95 + 0.02, 2.545, 2.565, SG, bev=0.008))
    # chassis rails, axle, wheels
    for sd in (1, -1):
        P.append(L.box2("chassis", -2.9, 3.0, sd * 0.55 - 0.035, sd * 0.55 + 0.035, 0.29, 0.42, FS, bev=0.006))
    P.append(L.cyl("axle", (-0.3, -0.93, 0.3), (-0.3, 0.93, 0.3), 0.04, FS, verts=12))
    for sd in (1, -1):
        P.append(L.box2("arm", -0.3, 0.1, sd * 0.6 - 0.04, sd * 0.6 + 0.04, 0.28, 0.36, FS, bev=0.008))
        P += wheel("w", (-0.3, sd * 1.0, 0.30), 0.30, 0.165, 0.18, TY, FS, verts=36)
    # A-frame drawbar, coupling head, handbrake, jockey wheel (on the -Y member), front locker
    for sd in (1, -1):
        p0, p1 = Vector((2.95, sd * 0.55, 0.36)), Vector((4.1, sd * 0.06, 0.38))
        P.append(L.sweep("drawbar", [p0, p1], L.rect(0.07, 0.1), FS, sm=30))
    P.append(L.box2("coupling", 4.05, 4.24, -0.065, 0.065, 0.33, 0.47, FS, bev=0.04, seg=3))
    P.append(L.cyl("hitch_ball_cup", (4.2, 0, 0.33), (4.2, 0, 0.30), 0.045, FS, verts=12))
    P.append(L.tube("handbrake", [(3.95, 0.0, 0.44), (3.85, 0.0, 0.62)], 0.014, FS, verts=8))
    jx, jy = 3.72, -0.31
    P.append(L.box2("jockey_clamp", jx - 0.06, jx + 0.06, jy - 0.05, jy + 0.12, 0.31, 0.43, FS, bev=0.01))
    P.append(L.cyl("jockey_post", (jx, jy, 0.17), (jx, jy, 0.78), 0.03, FS, verts=12))
    P.append(L.tube("jockey_crank", [(jx, jy, 0.78), (jx, jy, 0.84), (jx + 0.1, jy, 0.84), (jx + 0.1, jy, 0.9)],
                    0.01, FS, verts=6))
    P.append(L.box2("jockey_fork", jx - 0.03, jx + 0.03, jy - 0.05, jy + 0.05, 0.1, 0.19, FS, bev=0.008))
    P += wheel("jw", (jx, jy, 0.1), 0.1, 0.06, 0.055, TY, FS, verts=20)
    P.append(L.box2("locker", 3.0, 3.5, -0.32, 0.32, 0.42, 0.8, CR, bev=0.05, seg=3))
    # corner steadies (lowered)
    for x, dxs in ((-2.75, -1), (2.7, 1)):
        for sd in (1, -1):
            p0 = Vector((x, sd * 0.55, 0.3))
            p1 = Vector((x + dxs * 0.22, sd * 0.55, 0.03))
            P.append(L.sweep("steady", [p0, p1], L.rect(0.04, 0.04), FS, sm=30))
            P.append(L.box2("pad", p1.x - 0.06, p1.x + 0.06, sd * 0.55 - 0.06, sd * 0.55 + 0.06, 0.0, 0.03, FS,
                            bev=0.005))
    return L.finish("Caravan", P, "bottom centre of the BODY footprint at the origin (body x -3..3, y +-1.15; "
                    "tyres + jockey wheel + steadies on z 0); drawbar toward +X",
                    notes="Touring caravan, body 6.0 x 2.3, roof 2.55, roof light top 2.60. Cream body with grey band "
                          "(z 0.88-1.05) and dark grey skirt (z < 0.56) via Lake_Caravan_Aluminium_Stripe. ASYMMETRIC: "
                          "entrance door + step + 3 windows on Blender -Y (UE +Y); 3 windows on Blender +Y (UE -Y); "
                          "jockey wheel on the -Y drawbar member. Wheel arches are boolean pockets (closed body). 1 axle "
                          "at x -0.3, 2 wheels; A-frame drawbar 1.2 m to the coupling at x 4.24; front locker; 4 "
                          "lowered corner steadies.")


# ================================================================================================ tents
def tent_ridge():
    L.reset()
    CV, PL_ = "Lake_Tent_Canvas", "Lake_Tent_Steel_Pole"
    Lh, hw, Hr, hwall, th = 1.5, 1.1, 1.6, 0.28, 0.01

    def outline(x):
        sag = 0.035 * (1 - (x / Lh) ** 2)
        pts = [(-hw, 0.0), (-hw, hwall)]
        a, b = Vector((-hw, hwall)), Vector((0.0, Hr))
        d = (b - a)
        nrm = Vector((d.y, -d.x)).normalized()        # inward (toward the tent interior / down)
        for u in (0.25, 0.5, 0.75):
            p = a.lerp(b, u) + nrm * (sag * math.sin(math.pi * u))
            pts.append((p.x, p.y))
        pts.append((0.0, Hr))
        pts += [(-y, z) for (y, z) in reversed(pts[1:-1])]
        pts.append((hw, 0.0))
        return pts

    def offset(pts, d):
        out = []
        n = len(pts)
        for i in range(n):
            p = Vector(pts[i])
            t = Vector(pts[min(i + 1, n - 1)]) - Vector(pts[max(i - 1, 0)])
            nin = Vector((t.y, -t.x)).normalized()
            q = p + nin * d
            if i in (0, n - 1):
                q.y = 0.0
            out.append((q.x, q.y))
        return out

    secs = []
    for x in lin(-Lh, Lh, 9):
        o = outline(x)
        i = offset(o, th)
        loop = o + list(reversed(i))
        secs.append([(x, y, z) for (y, z) in loop])
    P = [L.loft("shell", secs, CV, long=0, sm=30)]
    # end walls (inside the shell ends)
    for sx in (1, -1):
        inner = offset(outline(sx * Lh), th)
        x0 = sx * (Lh - 0.012)
        P.append(L.extrude("endwall", inner, min(x0, x0 + sx * 0.01), max(x0, x0 + sx * 0.01), CV, plane="YZ"))
    # closed door flaps on the +X end (two overlapping panels) + toggles
    xf = Lh - 0.002
    P.append(L.extrude("flapL", [(-0.44, 0.0), (0.04, 0.0), (0.04, 1.47), (-0.05, 1.47)], xf, xf + 0.006, CV,
                       plane="YZ"))
    P.append(L.extrude("flapR", [(-0.03, 0.0), (0.44, 0.0), (0.05, 1.47), (-0.03, 1.47)], xf + 0.006, xf + 0.012, CV,
                       plane="YZ"))
    for z in (0.35, 0.7, 1.05):
        P.append(L.cyl("toggle", (xf + 0.012, -0.03, z), (xf + 0.03, -0.03, z), 0.008, PL_, verts=8))
    # poles: uprights, ridge pole, spikes through the canvas
    for sx in (1, -1):
        P.append(L.cyl("upright", (sx * 1.45, 0, 0), (sx * 1.45, 0, Hr - 0.025), 0.0125, PL_, verts=10))
        P.append(L.cyl("spike", (sx * 1.45, 0, Hr - 0.03), (sx * 1.45, 0, Hr + 0.085), 0.006, PL_, verts=8))
    P.append(L.cyl("ridgepole", (-1.45, 0, Hr - 0.03), (1.45, 0, Hr - 0.03), 0.0125, PL_, verts=10))
    P.append(L.box2("groundsheet", -Lh + 0.015, Lh - 0.015, -hw + 0.015, hw - 0.015, 0.0, 0.008, CV, bev=0.0))
    # guy lines + pegs
    for sx in (1, -1):
        top = Vector((sx * 1.45, 0, Hr + 0.07))
        peg = Vector((sx * 2.1, 0, 0.02))
        P.append(L.tube("guy", [top, peg], 0.0028, CV, verts=6))
        P.append(L.cyl("peg", peg + Vector((-sx * 0.02, 0, -0.0)), peg + Vector((sx * 0.02, 0, 0.07)), 0.005, PL_,
                       verts=6))
        for sy in (1, -1):
            pc = Vector((sx * (Lh + 0.05), sy * (hw + 0.05), 0.0))
            P.append(L.cyl("cpeg", pc, pc + Vector((0, 0, 0.06)), 0.005, PL_, verts=6))
            P.append(L.tube("cline", [Vector((sx * Lh, sy * hw, 0.05)), pc + Vector((0, 0, 0.05))], 0.0025, CV,
                            verts=6))
    return L.finish("Tent_Ridge", P, "bottom centre of the tent body at the origin (bounds include the guy lines)",
                    notes="Ridge tent 3.0 x 2.2 x 1.6 (canvas body); guy lines to pegs 0.6 m beyond each end (overall "
                          "x -2.12..2.12). Walls are 1 cm closed solids; slopes sag 3.5 cm between the poles; closed "
                          "door flaps + toggles on the +X end; groundsheet; uprights + ridge pole inside, spikes "
                          "through the ridge.", ground=False)


def tent_dome():
    L.reset()
    CV, PL_ = "Lake_Tent_Canvas", "Lake_Tent_Steel_Pole"
    a, H, nth, R = 1.3, 1.4, 40, 8

    def plan(th):
        c, s = math.cos(th), math.sin(th)
        return (math.copysign(abs(c) ** (2 / 3), c) * a, math.copysign(abs(s) ** (2 / 3), s) * a)

    def Pt(th, t):
        px, py = plan(th)
        h = math.cos(t)                      # parabolic-ish dome: walls meet the ground at ~65 deg
        return Vector((px * h, py * h, H * (1.0 - h ** 2.4)))

    def nrm(th, t):
        e = 1e-4
        dth = Pt(th + e, t) - Pt(th - e, t)
        dt = Pt(th, t + e) - Pt(th, max(0.0, t - e))
        n = dth.cross(dt).normalized()
        p = Pt(th, t)
        if n.dot(p - Vector((0, 0, 0.3))) < 0:
            n = -n
        return n

    ths = [TAU * i / nth for i in range(nth)]
    ts = [(math.pi / 2) * (k / (R + 0.55)) for k in range(R + 1)]
    bm, uvl = L.bm_new()
    th_ = 0.01
    O, I = [], []
    for k, t in enumerate(ts):
        ro, ri = [], []
        for th in ths:
            p = Pt(th, t)
            q = p - nrm(th, t) * th_
            if k == 0:
                q.z = 0.0
            ro.append(bm.verts.new(p)); ri.append(bm.verts.new(q))
        O.append(ro); I.append(ri)
    ao, ai = bm.verts.new((0, 0, H)), bm.verts.new((0, 0, H - th_))
    for k in range(R):
        for i in range(nth):
            j = (i + 1) % nth
            bm.faces.new((O[k][i], O[k][j], O[k + 1][j], O[k + 1][i]))
            bm.faces.new((I[k][j], I[k][i], I[k + 1][i], I[k + 1][j]))
    for i in range(nth):
        j = (i + 1) % nth
        bm.faces.new((O[R][i], O[R][j], ao))
        bm.faces.new((I[R][j], I[R][i], ai))
        bm.faces.new((O[0][j], O[0][i], I[0][i], I[0][j]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    L.bm_uv_box(bm, uvl, 0)
    P = [L.obj_from_bm("shell", bm, CV, smooth=50)]
    # door: D-shaped closed slab on the +X side
    bm, uvl = L.bm_new()
    nu, nw = 10, 7
    tw = 0.36

    def ttop(th):
        return 0.98 * math.sqrt(max(0.0, 1 - (th / 0.38) ** 2))
    G = {}
    for d, key in ((0.0015, "i"), (0.007, "o")):
        for iu in range(nu + 1):
            th = -tw + 2 * tw * iu / nu
            for iw in range(nw + 1):
                t = ttop(th) * iw / nw
                p = Pt(th, t) + nrm(th, t) * d
                if iw == 0:
                    p.z = 0.004 if key == "o" else 0.0
                G[(key, iu, iw)] = bm.verts.new(p)
    for iu in range(nu):
        for iw in range(nw):
            o = [G[("o", iu, iw)], G[("o", iu + 1, iw)], G[("o", iu + 1, iw + 1)], G[("o", iu, iw + 1)]]
            i = [G[("i", iu, iw)], G[("i", iu + 1, iw)], G[("i", iu + 1, iw + 1)], G[("i", iu, iw + 1)]]
            bm.faces.new(o)
            bm.faces.new(list(reversed(i)))
    border = [(iu, 0) for iu in range(nu)] + [(nu, iw) for iw in range(nw)] + \
             [(iu, nw) for iu in range(nu, 0, -1)] + [(0, iw) for iw in range(nw, 0, -1)]
    for k in range(len(border)):
        u0, w0 = border[k]
        u1, w1 = border[(k + 1) % len(border)]
        bm.faces.new((G[("o", u0, w0)], G[("o", u1, w1)], G[("i", u1, w1)], G[("i", u0, w0)]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    L.bm_uv_box(bm, uvl, 1)
    P.append(L.obj_from_bm("door", bm, CV, smooth=50))
    # zip line around the door (pole slot, small)
    zp = [Pt(-tw, 0.0) + nrm(-tw, 0.0) * 0.008]
    for iu in range(nu + 1):
        th = -tw + 2 * tw * iu / nu
        zp.append(Pt(th, ttop(th)) + nrm(th, ttop(th)) * 0.008)
    zp.append(Pt(tw, 0.0) + nrm(tw, 0.0) * 0.008)
    zp[0].z = zp[-1].z = 0.01
    P.append(L.tube("zip", zp, 0.0035, PL_, verts=6))
    # two crossing pole arches along the diagonals (outside the fly) + pole feet
    for th0 in (math.pi / 4, 3 * math.pi / 4):
        pts = [Pt(th0, t) + nrm(th0, t) * 0.012 for t in lin(0.0, math.pi / 2 - 0.02, 12)]
        pts += [Pt(th0 + math.pi, t) + nrm(th0 + math.pi, t) * 0.012 for t in lin(math.pi / 2 - 0.02, 0.0, 12)]
        pts[0].z = pts[-1].z = 0.01
        P.append(L.tube("pole", pts, 0.0055, PL_, verts=8))
        for p in (pts[0], pts[-1]):
            P.append(L.cyl("foot", p - Vector((0, 0, 0.01)), p + Vector((0, 0, 0.04)), 0.012, PL_, verts=8))
    # ground sheet
    gs = [plan(th) for th in ths]
    gs = [(x * 0.985, y * 0.985) for (x, y) in gs]
    P.append(L.extrude("groundsheet", gs, 0.0, 0.008, CV, plane="XY"))
    return L.finish("Tent_Dome", P, "bottom centre at the origin", notes="Dome tent 2.6 x 2.6 x 1.4, squircle plan, "
                    "1 cm closed shell, two crossing pole arches outside (steel slot), D-shaped closed door panel + "
                    "zip line on the +X side (Blender +X = UE +X), groundsheet.", ground=True)


# ================================================================================================ flag + pole
def flag():
    L.reset()
    W, Hh, nx, nz, th = 1.5, 1.0, 12, 8, 0.003
    bm = bmesh.new()
    uvl = bm.loops.layers.uv.new("UVMap")
    col = bm.verts.layers.float_color.new("Col")
    V = {}
    for side, y in ((0, -th / 2), (1, th / 2)):
        for i in range(nx + 1):
            for j in range(nz + 1):
                v = bm.verts.new((W * i / nx, y, Hh * j / nz))
                v[col] = (i / nx, j / nz, 0.0, 1.0)
                V[(side, i, j)] = v
    for i in range(nx):
        for j in range(nz):
            for side in (0, 1):
                vs = [V[(side, i, j)], V[(side, i + 1, j)], V[(side, i + 1, j + 1)], V[(side, i, j + 1)]]
                f = bm.faces.new(vs if side == 0 else list(reversed(vs)))
                for l in f.loops:
                    l[uvl].uv = (l.vert.co.x / W, l.vert.co.z / Hh)
    border = [(i, 0) for i in range(nx)] + [(nx, j) for j in range(nz)] + [(i, nz) for i in range(nx, 0, -1)] + \
             [(0, j) for j in range(nz, 0, -1)]
    for k in range(len(border)):
        a, b = border[k], border[(k + 1) % len(border)]
        f = bm.faces.new((V[(0, a[0], a[1])], V[(0, b[0], b[1])], V[(1, b[0], b[1])], V[(1, a[0], a[1])]))
        for l in f.loops:
            l[uvl].uv = (l.vert.co.x / W, l.vert.co.z / Hh)
    ob = L.obj_from_bm("flag", bm, "Lake_Flag_Fabric", smooth=60)
    return L.finish("Flag", [ob], "hoist edge on the local Z axis at x = 0 (bottom corner at the origin), cloth "
                    "extends +X", notes="Flag cloth 1.5 x 1.0 m, 12 x 8 quads per face, 3 mm closed slab (single-sided "
                    "material OK). UV0 0..1 over the cloth: u = 0 at the hoist -> 1 at the fly end, v = 0 bottom -> 1 "
                    "top (same on both faces). COLOR_0 (linear): R = 0 at the hoist -> 1 at the fly (WPO wave weight), "
                    "G = 0 bottom -> 1 top (spare), B = 0. Flat (the material animates it).", vcol=True)


def flag_pole():
    L.reset()
    AL = "Lake_FlagPole_Aluminium"
    prof = [(0, 0), (0.06, 0), (0.06, 0.08), (0.045, 0.1), (0.0325, 0.12), (0.02, 5.985), (0.034, 5.99),
            (0.034, 6.03), (0.014, 6.036)]
    rb, zc = 0.05, 6.084
    for k in range(3, 13):
        ph = math.pi * k / 12
        prof.append((max(0.0, rb * math.sin(ph)), zc - rb * math.cos(ph)))
    prof[-1] = (0.0, zc + rb)
    P = [L.lathe("pole", prof, AL, verts=20, sm=40)]
    P.append(L.box("cleat_base", (0.036, 0, 1.3), (0.012, 0.03, 0.05), AL, bev=0.004))
    P.append(L.box("cleat", (0.048, 0, 1.3), (0.016, 0.022, 0.16), AL, bev=0.006))
    P.append(L.torus("halyard_ring", 0.012, 0.003, AL, M=Matrix.Translation((0.036, 0, 6.01)) @ RX90, verts=10, minor=5))
    return L.finish("FlagPole_6m", P, "bottom centre at the origin", notes="Tapered aluminium flag pole, 6.5 cm -> "
                    "4 cm over 6.0 m, base collar, truck + ball finial (top 6.13 m), cleat at 1.3 m on +X "
                    "(Blender +X).")


# ================================================================================================ railing
def railing_post_parts(pref, x0):
    S = "Lake_Railing_Steel_Paint"
    P = [L.box2(pref + "post", x0, x0 + 0.06, -0.03, 0.03, 0.0, 1.07, S, bev=0.004),
         L.box2(pref + "plate", x0 - 0.025, x0 + 0.085, -0.055, 0.055, 0.0, 0.012, S, bev=0.003),
         L.box2(pref + "cap", x0 - 0.008, x0 + 0.068, -0.038, 0.038, 1.07, 1.085, S, bev=0.004),
         L.cyl(pref + "neck", (x0 + 0.03, 0, 1.085), (x0 + 0.03, 0, 1.1), 0.016, S, verts=12),
         L.sphere(pref + "ball", (x0 + 0.03, 0, 1.128), 0.033, S, verts=14, rings=8)]
    return P


def railing_panel():
    L.reset()
    S = "Lake_Railing_Steel_Paint"
    P = railing_post_parts("p", 0.0)
    x0, x1 = 0.06, 2.5
    P.append(L.box2("toprail", x0, x1, -0.006, 0.006, 0.975, 1.015, S, bev=0.002))
    P.append(L.cyl("handrail", (x0, 0, 1.029), (x1, 0, 1.029), 0.021, S, verts=16))
    P.append(L.box2("friezerail", x0, x1, -0.006, 0.006, 0.84, 0.865, S, bev=0.002))
    P.append(L.box2("bottomrail", x0, x1, -0.008, 0.008, 0.10, 0.14, S, bev=0.002))
    for k in range(1, 20):
        x = 0.125 * k
        P.append(L.cyl("baluster", (x, 0, 0.14), (x, 0, 0.975), 0.008, S, verts=10))
        P.append(L.sphere("knuckle", (x, 0, 0.47), 0.016, S, verts=10, rings=4))
    for k in range(1, 19):
        x = 0.125 * k + 0.0625
        P.append(L.torus("ring", 0.0475, 0.005, S, M=Matrix.Translation((x, 0, 0.92)) @ RX90, verts=14, minor=5))
    return L.finish("Railing_2m5", P, "bottom of the post's start face at the origin (post x 0..0.06, y -0.03..0.03); "
                    "the panel runs along +X to x 2.5 where the next panel's post starts",
                    notes="Promenade railing panel, wrought-iron style: 6 cm square post with base plate + ball cap, "
                          "flat-bar top rail + round handrail (top 1.05), frieze of 18 rings between balusters, 19 "
                          "round 16 mm balusters (every 0.125 m) with knuckles, bottom rail centred at 0.12. Tile "
                          "every 2.5 m; finish a run with SM_Lake_Railing_Post at the end. Symmetric about XZ.",
                    tri_budget=6000)


def railing_post():
    L.reset()
    return L.finish("Railing_Post", railing_post_parts("p", 0.0), "bottom of the post's start face at the origin "
                    "(post x 0..0.06, y -0.03..0.03)", notes="End post for SM_Lake_Railing_2m5 runs (place at the "
                    "run's end x = n * 2.5).", tri_budget=6000)


# ================================================================================================ fountain
STONE, WATER = "Lake_Fountain_Stone", "Lake_Fountain_Water"


def fountain_rim():
    L.reset()
    prof = [(6.5, -0.15), (6.5, 0.40), (6.515, 0.405), (6.53, 0.418), (6.552, 0.43), (6.562, 0.448), (6.566, 0.475),
            (6.562, 0.508), (6.548, 0.533), (6.525, 0.548), (6.5, 0.55), (6.06, 0.55), (6.035, 0.546),
            (6.018, 0.533), (6.01, 0.512), (6.01, 0.462), (6.02, 0.452), (6.05, 0.448), (6.05, -0.35),
            (6.28, -0.35), (6.28, -0.15)]
    prof = [(r, z) for (r, z) in reversed(prof)]
    ob = L.lathe("rim", prof, STONE, verts=18, a0=0.0, a1=math.pi / 4, closed=True, sm=35)
    return L.finish("Fountain_RimSeg", [ob], "fountain centre (basin axis) at the origin, paving level z 0",
                    notes="One 45 deg segment (angle 0..45 deg about +Z from +X) of the circular basin rim: wall "
                          "r 6.05..6.50, 0.45 thick, top 0.55; moulded coping lip overhangs to r 6.566 outside and "
                          "r 6.01 inside; outer face base at z -0.15, the inner face continues down to the basin floor "
                          "(z -0.35) via a step under the wall (r 6.05..6.28). Place 8 copies rotated by k*45 deg about "
                          "Z. UV0: u = arc length (m), v = profile length; top faces planar. Closed solid.")


def fountain_centre():
    L.reset()
    prof = [(0, -0.35), (0.8, -0.35), (0.8, -0.2), (0.76, -0.165), (0.66, -0.155), (0.62, -0.1), (0.62, 0.02),
            (0.5, 0.06), (0.34, 0.09), (0.27, 0.16), (0.23, 0.3), (0.2, 0.45), (0.19, 0.58), (0.21, 0.64),
            (0.25, 0.67), (0.25, 0.71), (0.32, 0.74), (0.55, 0.79), (0.82, 0.86), (1.05, 0.93), (1.17, 0.975),
            (1.2, 1.0), (1.215, 1.03), (1.21, 1.06), (1.18, 1.075), (1.14, 1.07), (1.11, 1.045), (0.9, 0.99),
            (0.6, 0.945), (0.35, 0.915), (0.17, 0.9), (0.14, 0.93), (0.12, 1.1), (0.11, 1.35), (0.11, 1.55),
            (0.125, 1.72), (0.16, 1.78), (0.16, 1.82), (0.26, 1.86), (0.38, 1.91), (0.47, 1.96), (0.5, 2.0),
            (0.508, 2.025), (0.5, 2.05), (0.475, 2.058), (0.45, 2.045), (0.3, 2.005), (0.12, 1.985), (0.075, 1.99),
            (0.065, 2.04), (0.085, 2.09), (0.092, 2.13), (0.07, 2.17), (0.035, 2.19), (0.03, 2.205), (0.05, 2.235),
            (0.055, 2.265), (0.04, 2.3), (0.018, 2.325), (0, 2.34)]
    P = [L.lathe("fountain", prof, STONE, verts=48, sm=32)]
    P.append(L.cyl("water_low", (0, 0, 1.01), (0, 0, 1.035), 1.135, WATER, verts=48))
    P.append(L.cyl("water_up", (0, 0, 2.0), (0, 0, 2.025), 0.462, WATER, verts=32))
    return L.finish("Fountain_Centre", P, "fountain axis at the origin; base at z -0.35 (the basin floor top)",
                    notes="Two-tier stone fountain: plinth r 0.8, pedestal, lower bowl dia 2.4 (rim z 1.0-1.075), "
                          "upper bowl dia 1.0 (rim z 2.0-2.058), finial top z 2.34 (2.69 tall from its base). Thin "
                          "water discs (Lake_Fountain_Water) sit in both bowls. Closed solids.")


def fountain_floor():
    L.reset()
    ob = L.cyl("floor", (0, 0, -0.55), (0, 0, -0.35), 6.1, STONE, verts=96, sm=30)
    return L.finish("Fountain_Floor", [ob], "fountain axis at the origin; top face at z -0.35",
                    notes="Basin floor disc r 6.1, 0.2 thick (z -0.55..-0.35). UV0 planar on the top (world metres).")


def fountain_water():
    L.reset()
    ob = L.cyl("water", (0, 0, 0.28), (0, 0, 0.30), 6.1, WATER, verts=96, sm=30)
    return L.finish("Fountain_Water", [ob], "fountain axis at the origin; top face at z 0.30",
                    notes="Basin water disc r 6.1, 2 cm thick (z 0.28..0.30); its rim hides inside the rim wall "
                          "(inner face r 6.05). UV0 planar top (world metres).")


# ================================================================================================ buoy
def buoy():
    L.reset()
    O = "Lake_Buoy_Plastic_Orange"
    r, zc = 0.225, 0.225 - 0.4 * 0.45
    P = [L.sphere("ball", (0, 0, zc), r, O, verts=24, rings=14)]
    P.append(L.cyl("boss", (0, 0, zc + r - 0.03), (0, 0, zc + r + 0.025), 0.05, O, verts=16, bev=0.008))
    P.append(L.torus("ring", 0.055, 0.013, O, M=Matrix.Translation((0, 0, zc + r + 0.075)) @ RX90, verts=16,
                     minor=8))
    P.append(L.cyl("boss_b", (0, 0, zc - r - 0.02), (0, 0, zc - r + 0.03), 0.04, O, verts=16, bev=0.006))
    P.append(L.torus("eye", 0.035, 0.01, O, M=Matrix.Translation((0, 0, zc - r - 0.05)) @ RX90, verts=12, minor=6))
    return L.finish("Buoy", P, "waterline centre at the origin (40 % of the 0.45 m ball submerged)",
                    notes="Orange mooring buoy, ball dia 0.45 (z -0.18..0.27), moulded top boss + lifting ring (top "
                          "z 0.40), bottom chain eye (z -0.25). Closed solids.")
