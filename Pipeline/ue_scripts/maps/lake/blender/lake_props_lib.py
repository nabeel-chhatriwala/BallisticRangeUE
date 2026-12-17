# W14 LAKE props: shared Blender helpers for gen_props.py (standalone copy; patterns adapted from the KIT prop
# library: glb export, join/apply, bevel + weighted normals). Frame: metres, Blender Z up, length along +X.
# Every builder creates UV0 ("UVMap") at creation time in the part's own frame, WORLD SCALE (1 UV unit = 1 m);
# later rigid moves keep the scale. Materials are only NAMED SLOTS (flat base colour for previews).
import bpy, bmesh, json, math, os, time
from mathutils import Vector, Matrix, Euler, Quaternion

OUT = "/mnt/c/Users/confido_employee/ue_assets_w14/lake/gen"
MANIFEST = os.path.join(OUT, "manifest.json")
TAU = 2.0 * math.pi
UP = Vector((0, 0, 1))

# ------------------------------------------------------------------------------------------------ slot table
# tex = Poly Haven id under ue_assets_w14/lake/ph (or None); tint = linear multiplier on the texture (or the linear
# base colour when tex is None); uvScale = UV multiplier (0.5 -> the texture spans 2 m); preview = flat colour used
# for the Blender preview / glTF baseColorFactor when the slot is textured.
SLOTS = {
    # reeds (single-sided ribbons -> twoSided)
    "Lake_Reed_Leaf": dict(tex=None, tint=[0.085, 0.13, 0.035], uvScale=1.0, roughness=0.55, metallic=0.0,
                           twoSided=True),
    "Lake_Reed_Leaf_Head": dict(tex=None, tint=[0.13, 0.075, 0.04], uvScale=1.0, roughness=0.8, metallic=0.0,
                                twoSided=True),
    # boats
    "Lake_Hull_Timber_Paint_White": dict(tex=None, tint=[0.78, 0.78, 0.76], uvScale=1.0, roughness=0.35,
                                         metallic=0.0, twoSided=False),
    "Lake_Hull_Timber_Varnish": dict(tex="wood_floor_deck", tint=[1.0, 0.92, 0.82], uvScale=0.556, roughness=0.35,
                                     metallic=0.0, twoSided=False, preview=[0.30, 0.12, 0.04]),
    "Lake_Fitting_Steel": dict(tex=None, tint=[0.62, 0.62, 0.64], uvScale=1.0, roughness=0.3, metallic=1.0,
                               twoSided=False),
    "Lake_Hull_GRP_Plastic_White": dict(tex=None, tint=[0.80, 0.80, 0.78], uvScale=1.0, roughness=0.25,
                                        metallic=0.0, twoSided=False),
    "Lake_Mast_Aluminium": dict(tex=None, tint=[0.75, 0.76, 0.78], uvScale=1.0, roughness=0.35, metallic=1.0,
                                twoSided=False),
    "Lake_Sail_Canvas": dict(tex=None, tint=[0.70, 0.68, 0.62], uvScale=1.0, roughness=0.85, metallic=0.0,
                             twoSided=False),
    "Lake_Hull_GRP_Plastic_Navy": dict(tex=None, tint=[0.012, 0.022, 0.065], uvScale=1.0, roughness=0.3,
                                       metallic=0.0, twoSided=False),
    "Lake_Hull_GRP_Plastic_Stripe": dict(tex=None, tint=[0.90, 0.60, 0.02], uvScale=1.0, roughness=0.3,
                                         metallic=0.0, twoSided=False),
    "Lake_Glass_Window": dict(tex=None, tint=[0.02, 0.026, 0.032], uvScale=1.0, roughness=0.05, metallic=0.0,
                              twoSided=False),
    "Lake_Rail_Steel": dict(tex=None, tint=[0.70, 0.70, 0.72], uvScale=1.0, roughness=0.22, metallic=1.0,
                            twoSided=False),
    "Lake_Fender_Rubber": dict(tex=None, tint=[0.03, 0.032, 0.036], uvScale=1.0, roughness=0.6, metallic=0.0,
                               twoSided=False),
    "Lake_Engine_Plastic_Grey": dict(tex=None, tint=[0.22, 0.23, 0.24], uvScale=1.0, roughness=0.4, metallic=0.0,
                                     twoSided=False),
    # land props
    "Lake_HayBale_Sack": dict(tex="withered_grass", tint=[1.12, 0.98, 0.62], uvScale=0.5, roughness=0.9,
                              metallic=0.0, twoSided=False, preview=[0.42, 0.30, 0.13]),
    "Lake_Mower_Steel_Paint_Red": dict(tex=None, tint=[0.42, 0.025, 0.015], uvScale=1.0, roughness=0.35,
                                       metallic=0.0, twoSided=False),
    "Lake_Mower_Seat_Plastic": dict(tex=None, tint=[0.018, 0.018, 0.02], uvScale=1.0, roughness=0.5, metallic=0.0,
                                    twoSided=False),
    "Lake_Mower_Tyre_Rubber": dict(tex=None, tint=[0.02, 0.02, 0.02], uvScale=1.0, roughness=0.85, metallic=0.0,
                                   twoSided=False),
    "Lake_Mower_Steel_Deck": dict(tex=None, tint=[0.06, 0.062, 0.066], uvScale=1.0, roughness=0.45, metallic=0.0,
                                  twoSided=False),
    "Lake_Caravan_Aluminium_Cream": dict(tex=None, tint=[0.76, 0.70, 0.55], uvScale=1.0, roughness=0.35,
                                         metallic=0.0, twoSided=False),
    "Lake_Caravan_Aluminium_Stripe": dict(tex=None, tint=[0.16, 0.17, 0.18], uvScale=1.0, roughness=0.4,
                                          metallic=0.0, twoSided=False),
    "Lake_Tyre_Rubber": dict(tex=None, tint=[0.02, 0.02, 0.02], uvScale=1.0, roughness=0.85, metallic=0.0,
                             twoSided=False),
    "Lake_Frame_Steel": dict(tex=None, tint=[0.48, 0.49, 0.5], uvScale=1.0, roughness=0.5, metallic=1.0,
                             twoSided=False),
    "Lake_Tent_Canvas": dict(tex=None, tint=[0.16, 0.20, 0.10], uvScale=1.0, roughness=0.9, metallic=0.0,
                             twoSided=False),
    "Lake_Tent_Steel_Pole": dict(tex=None, tint=[0.55, 0.55, 0.57], uvScale=1.0, roughness=0.4, metallic=1.0,
                                 twoSided=False),
    "Lake_Flag_Fabric": dict(tex=None, tint=[0.62, 0.62, 0.62], uvScale=1.0, roughness=0.8, metallic=0.0,
                             twoSided=False),
    "Lake_FlagPole_Aluminium": dict(tex=None, tint=[0.80, 0.80, 0.82], uvScale=1.0, roughness=0.3, metallic=1.0,
                                    twoSided=False),
    "Lake_Railing_Steel_Paint": dict(tex=None, tint=[0.014, 0.022, 0.018], uvScale=1.0, roughness=0.45,
                                     metallic=0.0, twoSided=False),
    "Lake_Fountain_Stone": dict(tex="large_sandstone_blocks_01", tint=[1.05, 1.0, 0.92], uvScale=0.333,
                                roughness=0.85, metallic=0.0, twoSided=False, preview=[0.42, 0.37, 0.28]),
    "Lake_Fountain_Water": dict(tex=None, tint=[0.02, 0.045, 0.05], uvScale=1.0, roughness=0.03, metallic=0.0,
                                twoSided=False),
    "Lake_Buoy_Plastic_Orange": dict(tex=None, tint=[0.85, 0.16, 0.015], uvScale=1.0, roughness=0.35,
                                     metallic=0.0, twoSided=False),
}


# ------------------------------------------------------------------------------------------------ scene
def reset():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o, do_unlink=True)
    for coll in (bpy.data.meshes, bpy.data.curves, bpy.data.materials, bpy.data.images):
        for x in list(coll):
            try:
                coll.remove(x)
            except Exception:
                pass


def link(ob):
    bpy.context.scene.collection.objects.link(ob)
    return ob


def mat(slot):
    """the material for a named slot (created once per scene)"""
    assert slot in SLOTS, "unknown slot %s" % slot
    m = bpy.data.materials.get(slot)
    if m:
        return m
    s = SLOTS[slot]
    m = bpy.data.materials.new(slot)
    try:
        m.use_nodes = True
    except Exception:
        pass
    col = s.get("preview", s["tint"])
    b = m.node_tree.nodes.get("Principled BSDF")
    b.inputs["Base Color"].default_value = (col[0], col[1], col[2], 1)
    b.inputs["Roughness"].default_value = s["roughness"]
    b.inputs["Metallic"].default_value = s["metallic"]
    m.diffuse_color = (col[0], col[1], col[2], 1)
    m.roughness = s["roughness"]
    m.metallic = s["metallic"]
    m.use_backface_culling = not s["twoSided"]
    return m


# ------------------------------------------------------------------------------------------------ bmesh helpers
def bm_new():
    bm = bmesh.new()
    uv = bm.loops.layers.uv.new("UVMap")
    return bm, uv


def bm_uv_box(bm, uvl, long=0, faces=None, off=(0.0, 0.0, 0.0)):
    """world-scale box projection per face (dominant normal axis); u runs along axis `long` whenever that axis
    lies in the projection plane (wood grain / planks along the long axis)"""
    bm.normal_update()
    for f in (faces if faces is not None else bm.faces):
        n = f.normal
        ax = max(range(3), key=lambda i: abs(n[i]))
        a, b = {0: (1, 2), 1: (0, 2), 2: (0, 1)}[ax]
        if long == b:
            a, b = b, a
        for l in f.loops:
            co = l.vert.co
            l[uvl].uv = (co[a] + off[a], co[b] + off[b])


def bm_smooth(bm, angle=40.0):
    """smooth faces, sharp edges above `angle` degrees (and on open borders)"""
    lim = math.radians(angle)
    bm.normal_update()
    for f in bm.faces:
        f.smooth = True
    for e in bm.edges:
        if len(e.link_faces) == 2:
            try:
                e.smooth = e.calc_face_angle() < lim
            except ValueError:
                e.smooth = True
        else:
            e.smooth = True


def obj_from_bm(name, bm, slots, smooth=40.0, recalc=True):
    """bmesh -> linked object; slots: one slot name or a list (face material_index refers to the list)"""
    if recalc:
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if smooth is not None:
        bm_smooth(bm, smooth)
    me = bpy.data.meshes.new(name)
    bm.normal_update()
    bm.to_mesh(me)
    bm.free()
    ob = link(bpy.data.objects.new(name, me))
    for s in (slots if isinstance(slots, (list, tuple)) else [slots]):
        me.materials.append(mat(s))
    return ob


def place(ob, loc=None, rot=None, scale=None):
    if loc is not None:
        ob.location = loc
    if rot is not None:
        ob.rotation_euler = rot
    if scale is not None:
        ob.scale = scale
    return ob


def xform(ob, M):
    """transform mesh data by matrix M (keeps the object at identity)"""
    ob.data.transform(M)
    if M.determinant() < 0:
        bm = bmesh.new(); bm.from_mesh(ob.data)
        bmesh.ops.reverse_faces(bm, faces=bm.faces)
        bm.to_mesh(ob.data); bm.free()
    ob.data.update()
    return ob


def bevel(ob, width=0.01, segments=2, angle=35.0, harden=True):
    """angle-limited Bevel modifier (+ harden normals); applied when joined"""
    if width <= 0:
        return ob
    md = ob.modifiers.new("bevel", "BEVEL")
    md.width = width
    md.segments = segments
    md.limit_method = "ANGLE"
    md.angle_limit = math.radians(angle)
    md.harden_normals = harden
    md.miter_outer = "MITER_ARC"
    md.use_clamp_overlap = True
    return ob


def weighted_normals(ob, weight=50):
    """Weighted Normal modifier (face area, keep sharp): flat panels stay flat next to rounded bevels"""
    md = ob.modifiers.new("wn", "WEIGHTED_NORMAL")
    md.mode = "FACE_AREA"
    md.weight = weight
    md.keep_sharp = True
    return ob


def frame_matrix(origin, xa, ya, za=None):
    xa, ya = Vector(xa).normalized(), Vector(ya).normalized()
    za = Vector(za).normalized() if za is not None else xa.cross(ya).normalized()
    M = Matrix.Identity(4)
    for r in range(3):
        M[r][0], M[r][1], M[r][2], M[r][3] = xa[r], ya[r], za[r], origin[r]
    return M


def align_z(p0, p1):
    """matrix mapping local +Z (0..1) onto the segment p0 -> p1"""
    p0, p1 = Vector(p0), Vector(p1)
    d = p1 - p0
    return Matrix.Translation(p0) @ d.to_track_quat("Z", "Y").to_matrix().to_4x4() @ Matrix.Diagonal(
        (1, 1, d.length, 1))


# ------------------------------------------------------------------------------------------------ primitives
def box(name, c, s, slot, bev=0.01, seg=2, rot=None, long=None, bev_angle=35.0):
    """box by centre c and size s; UV box-projected in its own frame, u along the longest axis"""
    bm, uv = bm_new()
    bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:
        v.co = Vector((v.co.x * s[0], v.co.y * s[1], v.co.z * s[2]))
    bm_uv_box(bm, uv, long if long is not None else max(range(3), key=lambda i: s[i]))
    ob = obj_from_bm(name, bm, slot, smooth=30)
    place(ob, c, rot)
    b = min(bev, 0.45 * min(s))
    if b > 0.0005:
        bevel(ob, b, seg, bev_angle)
    return ob


def box2(name, x0, x1, y0, y1, z0, z1, slot, **kw):
    return box(name, ((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2), (x1 - x0, y1 - y0, z1 - z0), slot, **kw)


def lathe(name, prof, slot, verts=32, a0=0.0, a1=None, closed=False, sm=40.0, slots=None, matfun=None, M=None,
          caps=True, uv_planar_dot=0.8):
    """surface of revolution about local Z. prof [(r, z)] (r=0 closes onto the axis). a1=None: full turn, else a
    partial sweep a0..a1 with profile caps (closed profile -> closed solid). closed=True joins the last profile
    point to the first (ring sections). UV: u = angle * radius, v = profile arc length (world metres); faces facing
    along the axis get planar (x, y). matfun(face_centre) -> material index into slots. M: final placement matrix."""
    full = a1 is None
    span = TAU if full else (a1 - a0)
    ncol = verts if full else verts + 1
    angs = [a0 + span * i / verts for i in range(verts + 1)]
    bm, uvl = bm_new()
    rings, arc = [], [0.0]
    for k, (r, z) in enumerate(prof):
        if k:
            arc.append(arc[-1] + math.hypot(r - prof[k - 1][0], z - prof[k - 1][1]))
        if r <= 1e-7:
            rings.append(None)
            rings[-1] = bm.verts.new((0, 0, z))
        else:
            rings.append([bm.verts.new((r * math.cos(angs[i]), r * math.sin(angs[i]), z)) for i in range(ncol)])
    if closed:
        arc.append(arc[-1] + math.hypot(prof[0][0] - prof[-1][0], prof[0][1] - prof[-1][1]))
    pairs = [(k, k + 1) for k in range(len(prof) - 1)]
    if closed:
        pairs.append((len(prof) - 1, 0))
    for pi, (ka, kb) in enumerate(pairs):
        ra, rb = rings[ka], rings[kb]
        va, vb = arc[pi], arc[pi + 1]
        if not isinstance(ra, list) and not isinstance(rb, list):
            continue
        for i in range(verts):
            j = i + 1
            jj = j % ncol if full else j
            if not isinstance(ra, list):
                vs = (ra, rb[i], rb[jj]); cols = ((i + 0.5, va), (i, vb), (j, vb))
            elif not isinstance(rb, list):
                vs = (ra[i], ra[jj], rb); cols = ((i, va), (j, va), (i + 0.5, vb))
            else:
                vs = (ra[i], ra[jj], rb[jj], rb[i]); cols = ((i, va), (j, va), (j, vb), (i, vb))
            try:
                f = bm.faces.new(vs)
            except ValueError:
                continue
            f.normal_update()
            rr = [math.hypot(v.co.x, v.co.y) for v in vs]
            rav = max(1e-4, sum(rr) / len(rr))
            planar = abs(f.normal.z) > uv_planar_dot
            for l, (ci, vv) in zip(f.loops, cols):
                if planar:
                    l[uvl].uv = (l.vert.co.x, l.vert.co.y)
                else:
                    l[uvl].uv = (angs[0] * rav + span * ci / verts * rav, vv)
    if caps:
        if not full:
            for col, rev in ((0, True), (verts, False)):
                vs = [rings[k] if not isinstance(rings[k], list) else rings[k][col] for k in range(len(prof))]
                # drop duplicate axis verts
                seen, vv = set(), []
                for v in vs:
                    if v not in seen:
                        seen.add(v); vv.append(v)
                if len(vv) >= 3:
                    f = bm.faces.new(list(reversed(vv)) if rev else vv)
                    for l in f.loops:
                        l[uvl].uv = (math.hypot(l.vert.co.x, l.vert.co.y), l.vert.co.z)
        elif not closed:
            for k in (0, len(prof) - 1):
                if isinstance(rings[k], list):
                    f = bm.faces.new(rings[k])
                    for l in f.loops:
                        l[uvl].uv = (l.vert.co.x, l.vert.co.y)
    if slots and matfun:
        for f in bm.faces:
            f.material_index = matfun(f.calc_center_median())
    ob = obj_from_bm(name, bm, slots or slot, smooth=sm)
    if M is not None:
        xform(ob, M)
    return ob


def cyl(name, p0, p1, r, slot, r1=None, verts=16, caps=True, bev=0.0, seg=2, sm=40.0):
    """cylinder / frustum from p0 (radius r) to p1 (radius r1); closed when caps"""
    r1 = r if r1 is None else r1
    L = (Vector(p1) - Vector(p0)).length
    prof = [(r, 0.0), (r1, L)]
    if caps:
        prof = [(0.0, 0.0)] + prof + [(0.0, L)]
    ob = lathe(name, prof, slot, verts=verts, sm=sm, M=align_z(p0, p1) @ Matrix.Diagonal((1, 1, 1 / max(L, 1e-9), 1)))
    if bev > 0:
        bevel(ob, min(bev, 0.45 * min(r, r1), 0.45 * L), seg)
    return ob


def sphere(name, c, r, slot, verts=16, rings=8, sz=1.0):
    prof = [(r * math.sin(math.pi * k / rings), -r * sz * math.cos(math.pi * k / rings)) for k in range(rings + 1)]
    prof[0] = (0.0, prof[0][1]); prof[-1] = (0.0, prof[-1][1])
    return lathe(name, prof, slot, verts=verts, sm=80, M=Matrix.Translation(Vector(c)))


def torus(name, R, r, slot, M=None, verts=24, minor=8):
    prof = [(R + r * math.cos(TAU * k / minor), r * math.sin(TAU * k / minor)) for k in range(minor)]
    return lathe(name, prof, slot, verts=verts, closed=True, caps=False, sm=70, M=M)


def _tangents(P, closed):
    n = len(P)
    T = []
    for i in range(n):
        if closed:
            d = P[(i + 1) % n] - P[i - 1]
        elif i == 0:
            d = P[1] - P[0]
        elif i == n - 1:
            d = P[-1] - P[-2]
        else:
            d = (P[i + 1] - P[i]).normalized() + (P[i] - P[i - 1]).normalized()
        T.append(d.normalized())
    return T


def sweep(name, pts, prof, slot, side=None, closed=False, caps=True, scale=None, sm=40.0, up=UP, miter=True,
          slots=None, matfun=None):
    """sweep a closed 2D profile [(a, b)] (a along the side vector, b along up) along a polyline.
    side: fixed side vector (planar paths) or None (rotation-minimising frame starting from up x T).
    scale(t) -> s or (sa, sb) with t = 0..1 along the path. UV: u = path length, v = profile perimeter (metres).
    closed path -> ring tube; open path + caps -> closed solid."""
    P = [Vector(p) for p in pts]
    n = len(P)
    T = _tangents(P, closed)
    S = []
    for i in range(n):
        if side is not None:
            s = Vector(side) - T[i] * Vector(side).dot(T[i])
        elif i == 0:
            s = up.cross(T[0])
            if s.length < 1e-4:
                s = Vector((1, 0, 0)).cross(T[0])
        else:
            s = S[-1] - T[i] * S[-1].dot(T[i])
            if s.length < 1e-6:
                s = up.cross(T[i])
        S.append(s.normalized())
    U = [T[i].cross(S[i]) for i in range(n)]
    L = [0.0]
    for i in range(1, n):
        L.append(L[-1] + (P[i] - P[i - 1]).length)
    tot = max(L[-1], 1e-9)
    m = len(prof)
    per = [0.0]
    for k in range(1, m + 1):
        a, b = prof[k % m], prof[k - 1]
        per.append(per[-1] + math.hypot(a[0] - b[0], a[1] - b[1]))
    bm, uvl = bm_new()
    rings = []
    for i in range(n):
        sc = scale(L[i] / tot) if scale else 1.0
        sa, sb = (sc, sc) if not isinstance(sc, (tuple, list)) else sc
        ring = []
        for (a, b) in prof:
            ring.append(bm.verts.new(P[i] + S[i] * a * sa + U[i] * b * sb))
        rings.append(ring)
    segs = n if closed else n - 1
    for i in range(segs):
        ra, rb = rings[i], rings[(i + 1) % n]
        la, lb = L[i], (L[i + 1] if i + 1 < n else L[-1] + (P[0] - P[-1]).length)
        for k in range(m):
            k2 = (k + 1) % m
            f = bm.faces.new((ra[k], ra[k2], rb[k2], rb[k]))
            for l, uv in zip(f.loops, ((la, per[k]), (la, per[k + 1]), (lb, per[k + 1]), (lb, per[k]))):
                l[uvl].uv = uv
    if caps and not closed:
        for ring, rev, i in ((rings[0], True, 0), (rings[-1], False, n - 1)):
            f = bm.faces.new(list(reversed(ring)) if rev else ring)
            for l in f.loops:
                d = l.vert.co - P[i]
                l[uvl].uv = (d.dot(S[i]), d.dot(U[i]))
    if slots and matfun:
        for f in bm.faces:
            f.material_index = matfun(f.calc_center_median())
    return obj_from_bm(name, bm, slots or slot, smooth=sm)


def circle(r, n=8, a0=None):
    a0 = (math.pi / n) if a0 is None else a0
    return [(r * math.cos(a0 + TAU * k / n), r * math.sin(a0 + TAU * k / n)) for k in range(n)]


def tube(name, pts, r, slot, verts=8, caps=True, r1=None, closed=False, side=None, sm=50.0):
    sc = None
    if r1 is not None:
        sc = lambda t: (r + (r1 - r) * t) / r
    return sweep(name, pts, circle(r, verts), slot, side=side, closed=closed, caps=caps, scale=sc, sm=sm)


def rect(w, h, cx=0.0, cy=0.0):
    return [(cx - w / 2, cy - h / 2), (cx + w / 2, cy - h / 2), (cx + w / 2, cy + h / 2), (cx - w / 2, cy + h / 2)]


def rrect(w, h, r, seg=4, cx=0.0, cy=0.0):
    """rounded rectangle outline (CCW), 4*(seg+1) points"""
    r = min(r, w / 2 - 1e-4, h / 2 - 1e-4)
    out = []
    for (qx, qy, a0) in ((w / 2 - r, -h / 2 + r, -math.pi / 2), (w / 2 - r, h / 2 - r, 0.0),
                         (-w / 2 + r, h / 2 - r, math.pi / 2), (-w / 2 + r, -h / 2 + r, math.pi)):
        for k in range(seg + 1):
            a = a0 + (math.pi / 2) * k / seg
            out.append((cx + qx + r * math.cos(a), cy + qy + r * math.sin(a)))
    return out


def rounded_poly(pts, radii, seg=6):
    """polygon with corners filleted (quadratic arcs); radii per corner (0 = sharp)"""
    P = [Vector(p) for p in pts]
    n = len(P)
    out = []
    for i in range(n):
        r = radii[i] if isinstance(radii, (list, tuple)) else radii
        a, b, c = P[i - 1], P[i], P[(i + 1) % n]
        if r <= 0:
            out.append(tuple(b)); continue
        da, dc = (a - b), (c - b)
        ra, rc = min(r, da.length * 0.49), min(r, dc.length * 0.49)
        s, e = b + da.normalized() * ra, b + dc.normalized() * rc
        for k in range(seg + 1):
            t = k / seg
            q = (1 - t) ** 2 * s + 2 * (1 - t) * t * b + t ** 2 * e
            out.append((q.x, q.y))
    return out


def poly_area(poly):
    return 0.5 * sum(poly[i][0] * poly[(i + 1) % len(poly)][1] - poly[(i + 1) % len(poly)][0] * poly[i][1]
                     for i in range(len(poly)))


def extrude(name, poly, d0, d1, slot, plane="XZ", bev=0.0, seg=2, long=None, sm=30.0, bev_angle=35.0):
    """polygon [(a, b)] extruded along the plane normal from d0 to d1. plane XZ: (x, z) along y; XY: (x, y) along
    z; YZ: (y, z) along x."""
    if poly_area(poly) < 0:
        poly = list(reversed(poly))
    def P(a, b, d):
        return {"XZ": (a, d, b), "XY": (a, b, d), "YZ": (d, a, b)}[plane]
    bm, uvl = bm_new()
    A = [bm.verts.new(P(a, b, d0)) for (a, b) in poly]
    B = [bm.verts.new(P(a, b, d1)) for (a, b) in poly]
    bm.faces.new(A)
    bm.faces.new(list(reversed(B)))
    n = len(poly)
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((A[i], A[j], B[j], B[i]))
    xs = [v.co for v in bm.verts]
    ext = [max(c[i] for c in xs) - min(c[i] for c in xs) for i in range(3)]
    bm_uv_box(bm, uvl, long if long is not None else max(range(3), key=lambda i: ext[i]))
    ob = obj_from_bm(name, bm, slot, smooth=sm)
    if bev > 0:
        bevel(ob, bev, seg, bev_angle)
    return ob


def panel(name, outline, thick, slot, M=None, bev=0.0, seg=2, inner=None, sm=30.0):
    """slab from a 2D outline in local XY, z 0..thick (inner outline with the same point count -> ring/frame);
    M places it (local x/y in the panel plane, local z = outward normal)"""
    if poly_area(outline) < 0:
        outline = list(reversed(outline))
        if inner:
            inner = list(reversed(inner))
    bm, uvl = bm_new()
    if inner is None:
        A = [bm.verts.new((a, b, 0.0)) for (a, b) in outline]
        B = [bm.verts.new((a, b, thick)) for (a, b) in outline]
        bm.faces.new(list(reversed(A)))
        bm.faces.new(B)
        n = len(outline)
        for i in range(n):
            j = (i + 1) % n
            bm.faces.new((A[i], A[j], B[j], B[i]))
    else:
        n = len(outline)
        assert len(inner) == n
        Ao = [bm.verts.new((a, b, 0.0)) for (a, b) in outline]
        Bo = [bm.verts.new((a, b, thick)) for (a, b) in outline]
        Ai = [bm.verts.new((a, b, 0.0)) for (a, b) in inner]
        Bi = [bm.verts.new((a, b, thick)) for (a, b) in inner]
        for i in range(n):
            j = (i + 1) % n
            bm.faces.new((Ao[i], Ao[j], Bo[j], Bo[i]))
            bm.faces.new((Ai[j], Ai[i], Bi[i], Bi[j]))
            bm.faces.new((Bo[i], Bo[j], Bi[j], Bi[i]))
            bm.faces.new((Ao[j], Ao[i], Ai[i], Ai[j]))
    xs = [v.co for v in bm.verts]
    ext = [max(c[i] for c in xs) - min(c[i] for c in xs) for i in range(3)]
    bm_uv_box(bm, uvl, max(range(3), key=lambda i: ext[i]))
    ob = obj_from_bm(name, bm, slot, smooth=sm)
    if M is not None:
        xform(ob, M)
    if bev > 0:
        bevel(ob, bev, seg)
    return ob


def catmull(pts, n=8):
    """Catmull-Rom samples through 3D points, n per segment"""
    P = [Vector(p) for p in pts]
    if len(P) < 3:
        return P
    ext = [P[0] + (P[0] - P[1])] + P + [P[-1] + (P[-1] - P[-2])]
    out = []
    for i in range(1, len(ext) - 2):
        p0, p1, p2, p3 = ext[i - 1], ext[i], ext[i + 1], ext[i + 2]
        for k in range(n):
            t = k / n
            out.append(0.5 * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t
                              + (-p0 + 3 * p1 - 3 * p2 + p3) * t * t * t))
    out.append(P[-1])
    return out


def bool_diff(ob, cutter, solver="EXACT"):
    """boolean difference with another object (cutter removed); applies existing modifiers first"""
    apply_mods(ob)
    apply_mods(cutter)
    bpy.context.view_layer.update()
    md = ob.modifiers.new("bool", "BOOLEAN")
    md.operation = "DIFFERENCE"
    md.object = cutter
    try:
        md.solver = solver
    except Exception:
        pass
    apply_mods(ob)
    bpy.data.objects.remove(cutter, do_unlink=True)
    return ob


# ------------------------------------------------------------------------------------------------ apply / join
def apply_tf(ob):
    bpy.context.view_layer.update()
    mw = ob.matrix_world.copy()
    if ob.type == "MESH" and mw != Matrix.Identity(4):
        ob.data.transform(mw)
        if mw.determinant() < 0:
            bm = bmesh.new(); bm.from_mesh(ob.data)
            bmesh.ops.reverse_faces(bm, faces=bm.faces)
            bm.to_mesh(ob.data); bm.free()
    ob.matrix_world = Matrix.Identity(4)
    return ob


def apply_mods(ob):
    bpy.context.view_layer.update()
    if ob.modifiers:
        dg = bpy.context.evaluated_depsgraph_get()
        me = bpy.data.meshes.new_from_object(ob.evaluated_get(dg), preserve_all_data_layers=True, depsgraph=dg)
        old = ob.data
        ob.modifiers.clear()
        ob.data = me
        if old.users == 0:
            bpy.data.meshes.remove(old)
    return ob


def dup(ob, name=None, M=None):
    """independent copy with an extra world matrix M applied on top"""
    bpy.context.view_layer.update()
    o = ob.copy()
    o.data = ob.data.copy()
    o.name = name or ob.name + "_d"
    link(o)
    if M is not None:
        o.matrix_world = M @ ob.matrix_world
    return o


def mirror_y(ob, name=None):
    return dup(ob, name, Matrix.Diagonal((1, -1, 1, 1)))


def mirror_x(ob, name=None):
    return dup(ob, name, Matrix.Diagonal((-1, 1, 1, 1)))


def sym_y(objs):
    """objs + their mirror copies across the XZ plane"""
    return list(objs) + [mirror_y(o) for o in objs]


def join(objs, name):
    objs = [o for o in objs if o is not None and o.type == "MESH"]
    for o in objs:
        apply_mods(o)
        apply_tf(o)
        if not o.data.uv_layers:
            o.data.uv_layers.new(name="UVMap")
        elif o.data.uv_layers[0].name != "UVMap":
            o.data.uv_layers[0].name = "UVMap"
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    if len(objs) > 1:
        bpy.ops.object.join()
    ob = bpy.context.view_layer.objects.active
    ob.name = name
    ob.data.name = name
    purge_loose(ob)
    return ob


def purge_loose(ob):
    bm = bmesh.new(); bm.from_mesh(ob.data)
    le = [e for e in bm.edges if not e.link_faces]
    if le:
        bmesh.ops.delete(bm, geom=le, context="EDGES")
    lv = [v for v in bm.verts if not v.link_faces]
    if lv:
        bmesh.ops.delete(bm, geom=lv, context="VERTS")
    if le or lv:
        bm.to_mesh(ob.data)
    bm.free()
    return ob


def tri_count(ob):
    return sum(len(p.vertices) - 2 for p in ob.data.polygons)


def mesh_stats(ob):
    bm = bmesh.new(); bm.from_mesh(ob.data)
    nm = sum(1 for e in bm.edges if len(e.link_faces) != 2)
    degen = sum(1 for f in bm.faces if f.calc_area() < 1e-10)
    bm.free()
    vs = [v.co for v in ob.data.vertices]
    mn = Vector((min(v.x for v in vs), min(v.y for v in vs), min(v.z for v in vs)))
    mx = Vector((max(v.x for v in vs), max(v.y for v in vs), max(v.z for v in vs)))
    return dict(nonmanifold=nm, degenerate=degen, mn=mn, mx=mx)


def r3(v):
    return [round(float(x), 4) for x in v]


def finish(name, objs, pivot, notes="", vcol=False, tri_budget=None, shift=None, closed_expect=True, ground=False):
    """join -> optional pivot shift (ground=True: bottom centre of the bounds -> origin) -> drop unused slots ->
    export SM_Lake_<name>.glb -> manifest record"""
    full = "SM_Lake_" + name
    ob = join(objs, full)
    if shift is not None:
        ob.data.transform(Matrix.Translation(Vector(shift)))
    if ground:
        st0 = mesh_stats(ob)
        mn, mx = st0["mn"], st0["mx"]
        ob.data.transform(Matrix.Translation(Vector((-(mn.x + mx.x) / 2, -(mn.y + mx.y) / 2, -mn.z))))
    used = set(p.material_index for p in ob.data.polygons)
    for i in reversed(range(len(ob.data.materials))):
        if i not in used:
            ob.data.materials.pop(index=i)
            for p in ob.data.polygons:
                if p.material_index > i:
                    p.material_index -= 1
    slots = [m.name for m in ob.data.materials if m]
    for s in slots:
        assert s in SLOTS, "bad slot %s" % s
    if vcol:
        ca = ob.data.color_attributes.get("Col")
        if ca:
            ob.data.color_attributes.active_color = ca
            try:
                ob.data.attributes.default_color_name = "Col"
                ob.data.attributes.active_color_name = "Col"
            except Exception:
                pass
    st = mesh_stats(ob)
    tris = tri_count(ob)
    if tri_budget and tris > tri_budget:
        print("WARN %s tris %d > budget %d" % (full, tris, tri_budget))
    closed = st["nonmanifold"] == 0
    if closed_expect and not closed:
        print("WARN %s not closed: %d non-manifold edges" % (full, st["nonmanifold"]))
    if st["degenerate"]:
        print("WARN %s: %d degenerate faces" % (full, st["degenerate"]))
    for o in list(bpy.data.objects):
        if o is not ob:
            bpy.data.objects.remove(o, do_unlink=True)
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, full + ".glb")
    bpy.ops.object.select_all(action="DESELECT")
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    kw = dict(filepath=path, export_format="GLB", use_selection=True, export_yup=True, export_apply=True,
              export_draco_mesh_compression_enable=False, export_cameras=False, export_lights=False,
              export_animations=False, export_skins=False, export_morph=False, export_tangents=False,
              export_vertex_color="ACTIVE" if vcol else "NONE", export_all_vertex_colors=False)
    bpy.ops.export_scene.gltf(**kw)
    mn, mx = st["mn"], st["mx"]
    rec = {"file": full + ".glb", "size": r3(mx - mn), "bounds_min": r3(mn), "bounds_max": r3(mx), "pivot": pivot,
           "tris": tris, "closed": closed, "slots": slots, "notes": notes}
    if not closed:
        rec["open_edges"] = st["nonmanifold"]
    print("PROP %s size %s tris %d closed %s slots %s" % (full, rec["size"], tris, closed, slots))
    return full, rec


def write_manifest(recs, frame_note):
    data = {}
    if os.path.exists(MANIFEST):
        try:
            data = json.load(open(MANIFEST))
        except Exception:
            data = {}
    meshes = data.get("meshes", {})
    meshes.update(recs)
    meshes = {k: meshes[k] for k in sorted(meshes)}
    used = sorted(set(s for r in meshes.values() for s in r["slots"]))
    slots = {}
    for s in used:
        d = SLOTS[s]
        slots[s] = {"tex": d["tex"], "tint": d["tint"], "uvScale": d["uvScale"], "roughness": d["roughness"],
                    "metallic": d["metallic"], "twoSided": d["twoSided"]}
    out = {"frame": frame_note, "meshes": meshes, "slots": slots,
           "generated": time.strftime("%Y-%m-%d %H:%M:%S")}
    tmp = MANIFEST + ".tmp"
    with open(tmp, "w") as fh:
        json.dump(out, fh, indent=1)
    os.replace(tmp, MANIFEST)
    return out


def loft(name, secs, slot, caps=True, ring=True, slots=None, matfun=None, long=0, sm=30.0, bev=0.0, seg=2):
    """loft through cross-sections (lists of 3D points, equal counts). ring=True: each section is a closed loop
    (closed solid with caps). UV: box projection, u along axis `long`"""
    bm, uvl = bm_new()
    R = [[bm.verts.new(Vector(p)) for p in s] for s in secs]
    m = len(secs[0])
    for i in range(len(R) - 1):
        for k in range(m if ring else m - 1):
            k2 = (k + 1) % m
            bm.faces.new((R[i][k], R[i][k2], R[i + 1][k2], R[i + 1][k]))
    if caps and ring:
        bm.faces.new(list(reversed(R[0])))
        bm.faces.new(R[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm_uv_box(bm, uvl, long)
    if slots and matfun:
        for f in bm.faces:
            f.material_index = matfun(f)
    ob = obj_from_bm(name, bm, slots or slot, smooth=sm)
    if bev > 0:
        bevel(ob, bev, seg)
    return ob
