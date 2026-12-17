# W14 KIT: fictional estate + SUV derived from the fictional BlenderKit sedan (bk:d3d94329) by geometry edits only.
# Used by props_veh_cars.py (CARS[...]["derive"]); runs in the final frame (nose +X, z up, ground z=0, metres),
# after the per-part palette materials exist and before decimation.
#   Both: the sedan is cut along a beltline surface z = belt(x) (bisect in a sheared space, wheels + mirrors kept) and a
#   new glasshouse is lofted on top: a base outline found by ray casts on the cut body, a rounded roof-edge outline,
#   ruled/bulged columns between them (windshield, A/B/C/D pillars, side + quarter glass, tailgate) and a crowned
#   roof cap. Glass gets a dark interior backing. New lamps / plate / cladding are "projected panels": a flat grid
#   clipped to a convex outline, ray-cast onto the body, offset a few mm, with a short wall down to the surface.
#   estate: sedan proportions, long roof to the tail, raked tailgate, tail lamps + light bar, blank plate, black rails.
#   suv:    +9 % wheels, +10 cm ride, taller doors, raised nose / tail, taller wider boxier glasshouse with an
#           upright tailgate, matte black arch / sill / bumper cladding, skid plates, silver rails, new tail lamps.
import bpy, bmesh, math, os, re
import numpy as np
from mathutils import Vector, Matrix
from mathutils.bvhtree import BVHTree
import props_lib as L

BODY, GLASS, TYRE, WHEEL, LIGHT, PLAST = range(6)


# ------------------------------------------------------------------------------------------------ helpers
def get_co(o):
    a = np.empty(len(o.data.vertices) * 3, dtype=np.float64)
    o.data.vertices.foreach_get("co", a)
    return a.reshape(-1, 3)


def set_co(o, a):
    o.data.vertices.foreach_set("co", np.ascontiguousarray(a, dtype=np.float32).ravel())
    o.data.update()


def smoothstep(e0, e1, x):
    t = np.clip((np.asarray(x, dtype=np.float64) - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def wheel_groups(obs):
    """tyre objects -> wheel centres; every object whose box sits inside a wheel envelope -> that wheel"""
    tyres = [o for o in obs if re.search(r"pilotsport|tyre|tire", o.name.lower())]
    cents = []
    for o in tyres:
        a = get_co(o); lo, hi = a.min(0), a.max(0)
        cents.append(((lo + hi) / 2, (hi[2] - lo[2]) / 2))
    groups = {}
    for o in obs:
        a = get_co(o)
        if not len(a):
            continue
        lo, hi = a.min(0), a.max(0)
        for i, (c, r) in enumerate(cents):
            if (lo[0] > c[0] - r - 0.02 and hi[0] < c[0] + r + 0.02 and hi[2] < 2 * r + 0.02 and
                    min(abs(lo[1]), abs(hi[1])) > 0.55 and np.sign(lo[1]) == np.sign(c[1]) == np.sign(hi[1])):
                groups[o.name] = i
                break
    return cents, groups


def tri_mesh(obs, classes, skip=()):
    verts, tris = [], []
    off = 0
    for o in obs:
        if o.name in skip:
            continue
        me = o.data
        me.calc_loop_triangles()
        n = len(me.loop_triangles)
        if not n:
            continue
        t = np.empty(n * 3, dtype=np.int64); me.loop_triangles.foreach_get("vertices", t)
        mi = np.empty(n, dtype=np.int64); me.loop_triangles.foreach_get("material_index", mi)
        t = t.reshape(-1, 3)[np.isin(mi, classes)]
        co = get_co(o)
        verts.append(co); tris.append(t + off); off += len(co)
    return np.concatenate(verts), np.concatenate(tris)


def bvh_of(obs, classes=(BODY, GLASS, LIGHT, PLAST), skip=()):
    v, t = tri_mesh(obs, classes, skip)
    return BVHTree.FromPolygons([tuple(x) for x in v.tolist()], t.tolist(), all_triangles=True)


class Ctx:
    def __init__(self, obs, mats, cell_uv):
        self.obs, self.mats, self.cell_uv = obs, mats, cell_uv
        self.new = []

    def uv(self, c, key):
        return self.cell_uv.get((c, ("x", key)), (0.5, 0.5))

    def cellify(self, ob, c, key):
        L.apply_mods(ob); L.apply_tf(ob)
        me = ob.data
        me.materials.clear()
        for m in self.mats:
            me.materials.append(m)
        me.polygons.foreach_set("material_index", np.full(len(me.polygons), c, dtype=np.int32))
        while me.uv_layers:
            me.uv_layers.remove(me.uv_layers[0])
        uvl = me.uv_layers.new(name="UVMap")
        uvl.data.foreach_set("uv", np.tile(np.array(self.uv(c, key), dtype=np.float32), len(me.loops)))
        me.update()
        self.new.append(ob)
        return ob


def clip_grid(poly, res):
    """flat grid (z=0) over the bounds of a convex polygon [(u, v)], clipped exactly to it"""
    P = [Vector((u, v, 0)) for u, v in poly]
    area = sum(P[i].x * P[(i + 1) % len(P)].y - P[(i + 1) % len(P)].x * P[i].y for i in range(len(P)))
    if area < 0:
        P.reverse()
    u0, u1 = min(p.x for p in P), max(p.x for p in P)
    v0, v1 = min(p.y for p in P), max(p.y for p in P)
    nu, nv = max(1, math.ceil((u1 - u0) / res)), max(1, math.ceil((v1 - v0) / res))
    bm = bmesh.new()
    G = [[bm.verts.new((u0 + (u1 - u0) * i / nu, v0 + (v1 - v0) * j / nv, 0)) for i in range(nu + 1)] for j in range(nv + 1)]
    for j in range(nv):
        for i in range(nu):
            bm.faces.new((G[j][i], G[j][i + 1], G[j + 1][i + 1], G[j + 1][i]))
    for i in range(len(P)):
        a, b = P[i], P[(i + 1) % len(P)]
        e = b - a
        nrm = Vector((e.y, -e.x, 0)).normalized()
        bmesh.ops.bisect_plane(bm, geom=bm.verts[:] + bm.edges[:] + bm.faces[:], plane_co=a, plane_no=nrm,
                               clear_outer=True, dist=1e-6)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-5)
    return bm


AX = {"y": (lambda u, v, s: (Vector((u, s * 3.0, v)), Vector((0, -s, 0)))),
      "x": (lambda u, v, s: (Vector((s * 4.0, u, v)), Vector((-s, 0, 0)))),
      "z": (lambda u, v, s: (Vector((u, v, 4.0)), Vector((0, 0, -1))))}


def project_bm(bm, axis, side, bvh, offset, wall=0.0):
    """move each grid vertex (u, v) onto the body along the axis ray, offset towards the viewer; optional wall"""
    miss = []
    under = {}
    for v in bm.verts:
        o, d = AX[axis](v.co.x, v.co.y, side)
        hit = bvh.ray_cast(o, d, 10.0)
        if hit[0] is None or (axis == "y" and abs(hit[0].y) < 0.55) or (axis == "x" and abs(hit[0].x) < 1.6):
            miss.append(v); continue      # went through an opening and hit the far side
        v.co = hit[0] - d * offset
        under[v] = hit[0] + d * 0.002
    if miss:
        bmesh.ops.delete(bm, geom=miss, context="VERTS")
    if wall:
        bnd = [e for e in bm.edges if len(e.link_faces) == 1]
        low = {}
        for e in bnd:
            for v in e.verts:
                if v not in low and v in under:
                    low[v] = bm.verts.new(under[v])
        for e in bnd:
            a, b = e.verts
            if a in low and b in low:
                try:
                    bm.faces.new((b, a, low[a], low[b]))
                except ValueError:
                    pass
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def panel(ctx, name, poly, axis, side, bvh, offset, c, key, res=0.025, wall=True):
    bm = clip_grid(poly, res)
    project_bm(bm, axis, side, bvh, offset, wall=offset if wall else 0)
    me = bpy.data.meshes.new(name); bm.to_mesh(me); bm.free()
    ob = L.link(bpy.data.objects.new(name, me))
    return ctx.cellify(ob, c, key)


def panels_lr(ctx, name, poly, bvh, offset, c, key, **kw):
    return [panel(ctx, name + "_L", poly, "y", 1, bvh, offset, c, key, **kw),
            panel(ctx, name + "_R", poly, "y", -1, bvh, offset, c, key, **kw)]


def arch_edge(bvh, xc, zc, side, angles, rmin=0.30, rmax=0.75, step=0.004, ymin=0.78):
    """radius of the wheel-arch opening edge per angle: first radius where a side ray hits the outer body skin"""
    R = []
    for a in angles:
        ca, sa = math.cos(math.radians(a)), math.sin(math.radians(a))
        found, r = None, rmin
        while r < rmax:
            o, d = AX["y"](xc + r * ca, zc + r * sa, side)
            h = bvh.ray_cast(o, d, 10.0)
            if h[0] is not None and abs(h[0].y) > ymin and h[1].dot(d) < -0.2:
                found = r
                break
            r += step
        R.append(found)
    ok = [r for r in R if r is not None]
    R = [r if r is not None else (max(ok) if ok else rmax) for r in R]
    R = np.array(R)
    Rm = np.array([np.median(R[max(0, i - 2):i + 3]) for i in range(len(R))])
    return Rm


def arch(ctx, name, xc, zc, w, a0, a1, bvh, offset, c, key, n=28):
    """cladding band round the wheel-arch opening (found by ray casts) in xz, projected on both sides"""
    out = []
    angles = [a0 + (a1 - a0) * k / n for k in range(n + 1)]
    for side in (1, -1):
        R = arch_edge(bvh, xc, zc, side, angles)
        bm = bmesh.new()
        rows = []
        for k, a in enumerate(angles):
            ca, sa = math.cos(math.radians(a)), math.sin(math.radians(a))
            rows.append([bm.verts.new((xc + r * ca, zc + r * sa, 0)) for r in (R[k] + 0.012, R[k] + w * 0.55, R[k] + w)])
        for k in range(n):
            for j in range(2):
                bm.faces.new((rows[k][j], rows[k + 1][j], rows[k + 1][j + 1], rows[k][j + 1]))
        project_bm(bm, "y", side, bvh, offset, wall=offset)
        me = bpy.data.meshes.new(name); bm.to_mesh(me); bm.free()
        out.append(ctx.cellify(L.link(bpy.data.objects.new(name + ("_L" if side > 0 else "_R"), me)), c, key))
    return out


def roof_z(bvh, x, y):
    h = bvh.ray_cast(Vector((x, y, 4.0)), Vector((0, 0, -1)), 10.0)
    return h[0].z if h[0] is not None else None


def roof_rails(ctx, bvh, x0, x1, y, lift, r, c, key, n=7):
    out = []
    for s in (1, -1):
        pts = []
        for k in range(n + 1):
            x = x0 + (x1 - x0) * k / n
            z = roof_z(bvh, x, s * y)
            if z is not None:
                pts.append((x, s * y, z + lift))
        if len(pts) < 3:
            continue
        rail = L.tube("rail", pts, r, ctx.mats[c], verts=10)
        out.append(ctx.cellify(rail, c, key))
        for x in (x0, x1):          # feet: short tapered posts down to the roof
            z = roof_z(bvh, x, s * y)
            if z is None:
                continue
            ft = L.cyl("foot", (x, s * y, z - 0.01), (x, s * y, z + lift), r * 1.6, ctx.mats[c], r1=r * 1.1, verts=10)
            out.append(ctx.cellify(ft, c, key))
    return out


def deform_all(obs, fn, skip=()):
    for o in obs:
        if o.name in skip:
            continue
        a = get_co(o)
        if len(a):
            set_co(o, fn(a))


# ------------------------------------------------------------------------------------------------ cut + greenhouse loft
def curve(pts, x):
    """piecewise-linear profile through (x, v) control points, x ascending or not"""
    pts = sorted(pts)
    return np.interp(x, [p[0] for p in pts], [p[1] for p in pts])


def smooth_curve(pts, lo=-3.0, hi=3.0, step=0.005, win=0.08):
    xs = np.arange(lo, hi + 1e-9, step)
    v = curve(pts, xs)
    n = max(1, int(win / step)) | 1
    v = np.convolve(np.pad(v, n // 2, mode="edge"), np.ones(n) / n, mode="valid")
    return lambda x: np.interp(x, xs, v)


def cut_above(obs, belt, keep):
    """bisect every part with the surface z = belt(x) and delete what is above (done in a sheared space)"""
    out = []
    for o in obs:
        if o.name in keep:
            out.append(o); continue
        a = get_co(o)
        if not len(a):
            continue
        b = belt(a[:, 0])
        if (a[:, 2] < b).all():
            out.append(o); continue
        if (a[:, 2] > b).all():
            bpy.data.objects.remove(o, do_unlink=True); continue
        a2 = a.copy(); a2[:, 2] -= b; set_co(o, a2)
        bm = bmesh.new(); bm.from_mesh(o.data)
        bmesh.ops.bisect_plane(bm, geom=bm.verts[:] + bm.edges[:] + bm.faces[:], plane_co=(0, 0, 0), plane_no=(0, 0, 1),
                               clear_outer=True, dist=1e-5)
        bm.to_mesh(o.data); bm.free()
        a = get_co(o)
        if not len(o.data.polygons):
            bpy.data.objects.remove(o, do_unlink=True); continue
        a[:, 2] += belt(a[:, 0]); set_co(o, a)
        out.append(o)
    return out


def resample(poly, n):
    """polyline [(x, y)] -> n points evenly by arc length"""
    P = np.asarray(poly, dtype=np.float64)
    d = np.r_[0, np.cumsum(np.linalg.norm(np.diff(P, axis=0), axis=1))]
    t = np.linspace(0, d[-1], n)
    return np.stack([np.interp(t, d, P[:, 0]), np.interp(t, d, P[:, 1])], 1)


def split_y(poly, yk):
    """polyline running from large |y| towards y=0: split where y crosses yk"""
    P = [tuple(p) for p in poly]
    for i in range(1, len(P)):
        if P[i - 1][1] >= yk > P[i][1]:
            t = (P[i - 1][1] - yk) / max(1e-9, P[i - 1][1] - P[i][1])
            q = (P[i - 1][0] + (P[i][0] - P[i - 1][0]) * t, yk)
            return P[:i] + [q], [q] + P[i:]
    return P, P[-1:] * 2


def base_outline(bvh, belt, gh):
    """left half of the greenhouse base in plan: [front, side..., rear...] polylines (front centre -> rear centre).
       side: lateral rays at z = belt(x); rear: polar rays around (x_polar, 0) at the tail belt height"""
    xcw, xpc, inset = gh["x_cowl"], gh["x_polar"], gh["inset"]
    side = []
    for x in np.arange(xcw, xpc - 1e-9, -0.02):
        z = float(belt(x))
        ys = []
        for sgn in (1, -1):
            h = bvh.ray_cast(Vector((x, sgn * 3.0, z)), Vector((0, -sgn, 0)), 6.0)
            if h[0] is not None:
                ys.append(abs(h[0].y))
        if ys:
            side.append((x, min(ys) - inset))
    rear = []
    zr = float(belt(gh["x_tail"]))
    for a in np.linspace(90, 180, 61):
        d = Vector((math.cos(math.radians(a)), math.sin(math.radians(a)), 0))
        o = Vector((xpc, 0, zr)) + d * 3.0
        h = bvh.ray_cast(o, -d, 6.0)
        if h[0] is not None:
            q = Vector((h[0].x, h[0].y, 0)) - d * inset
            rear.append((q.x, max(0.0, q.y)))
    rear[-1] = (rear[-1][0], 0.0)
    rear[0] = side[-1]
    yc = side[0][1]
    front = [(xcw + gh.get("cowl_bulge", 0.02) * (1 - (k / 10) ** 2), yc * k / 10) for k in range(11)]
    return front, side, rear


def roof_outline(gh):
    xf, xr, rc = gh["x_roof_f"], gh["x_roof_r"], gh["roof_corner"]
    yr = lambda x: float(curve(gh["roof_w"], x))
    front = [(xf + gh.get("roof_bulge", 0.02) * (1 - (k / 10) ** 2), (yr(xf) - rc) * k / 10) for k in range(11)]
    cf = [(xf - rc + rc * math.cos(math.radians(a)), yr(xf) - rc + rc * math.sin(math.radians(a))) for a in np.linspace(0, 90, 9)]
    side = [(x, yr(x)) for x in np.arange(xf - rc, xr + rc - 1e-9, -0.02)] + [(xr + rc, yr(xr))]
    cr = [(xr + rc - rc * math.sin(math.radians(a)), yr(xr) - rc + rc * math.cos(math.radians(a))) for a in np.linspace(0, 90, 9)]
    rear = [(xr - gh.get("roof_bulge_r", 0.015) * (1 - (k / 10) ** 2), (yr(xr) - rc) * (1 - k / 10)) for k in range(11)]
    return front + cf[1:], side, cr + rear[1:]


def seg_keys(side, keys):
    """split a side polyline (x descending) at the given x keys -> list of sub-polylines"""
    P = np.asarray(side)
    parts, cur = [], [tuple(P[0])]
    ks = list(keys)
    for i in range(1, len(P)):
        while ks and P[i][0] < ks[0] <= P[i - 1][0]:
            t = (P[i - 1][0] - ks[0]) / max(1e-9, P[i - 1][0] - P[i][0])
            q = tuple(P[i - 1] + (P[i] - P[i - 1]) * t)
            cur.append(q); parts.append(cur); cur = [q]; ks.pop(0)
        cur.append(tuple(P[i]))
    parts.append(cur)
    return parts


def gh_segments(bvh, belt, gh):
    bf, bs, br = base_outline(bvh, belt, gh)
    rf, rs, rr = roof_outline(gh)
    bsegs = [bf] + seg_keys(bs, gh["keys_base"]) + list(split_y(br, gh["y_key"]))
    rsegs = [rf] + seg_keys(rs, gh["keys_roof"]) + list(split_y(rr, gh["y_key"]))
    return bsegs, rsegs


def greenhouse(ctx, bvh, belt, gh):
    """new glasshouse. Columns s run round the left half (front centre -> rear centre, segments: 0 windshield,
       1..3 side windows A-B, B-C, C-D, 4 D-pillar / tailgate corner, 5 tailgate), mirrored to the right; rows t run
       from an embedded skirt under the belt cut up to the roof edge, then crowned roof-cap rings."""
    bsegs, rsegs = gh_segments(bvh, belt, gh)
    B, R, seg = [], [], []
    for i, (pb, pr, n) in enumerate(zip(bsegs, rsegs, gh["n_seg"])):
        b, r = resample(pb, n), resample(pr, n)
        if i:
            b, r = b[1:], r[1:]
        B.append(b); R.append(r); seg.append(np.full(len(b), i))
    B, R, seg = np.concatenate(B), np.concatenate(R), np.concatenate(seg)
    ns = len(B)
    zb = belt(B[:, 0])
    zre = curve(gh["roof_edge_z"], R[:, 0])
    tng = np.gradient(B, axis=0)
    nrm = np.stack([tng[:, 1], -tng[:, 0]], 1)
    nrm /= np.maximum(1e-9, np.linalg.norm(nrm, axis=1))[:, None]
    mid = int(np.argmax(np.abs(B[:, 1])))
    if nrm[mid, 1] < 0:
        nrm = -nrm
    nt = gh["n_rows"]
    bulge = np.array([gh["bulge"][int(k)] for k in seg])
    rows = [np.stack([B[:, 0] - nrm[:, 0] * 0.006, B[:, 1] - nrm[:, 1] * 0.006, zb - gh.get("skirt", 0.03)], 1)]
    for t in np.linspace(0, 1, nt):
        tt = t ** gh.get("t_pow", 1.0)
        xy = B * (1 - tt) + R * tt + nrm * (bulge * 4 * tt * (1 - tt))[:, None]
        rows.append(np.stack([xy[:, 0], xy[:, 1], zb * (1 - t) + zre * t], 1))
    G = np.stack(rows)
    Gm = G[:, ::-1].copy(); Gm[:, :, 1] *= -1
    full = np.concatenate([G, Gm[:, 1:-1]], 1)            # ring of columns, the y=0 front / rear columns shared
    ncol = full.shape[1]
    segf = np.concatenate([seg, seg[::-1][1:-1]])
    nrows = full.shape[0]
    bm = bmesh.new()
    V = [[bm.verts.new(tuple(full[r, c])) for c in range(ncol)] for r in range(nrows)]
    kinds = []
    for r in range(nrows - 1):
        for c in range(ncol):
            c2 = (c + 1) % ncol
            f = bm.faces.new((V[r][c], V[r][c2], V[r + 1][c2], V[r + 1][c]))
            q = full[r:r + 2][:, [c, c2]]
            kinds.append((f, gh_classify(r - 1, nt, int(segf[c]), int(segf[c2]), q, gh)))
    # roof cap: crowned arcs across the car between each left roof-edge vertex and its mirror
    xf_e, xr_e = float(R[:, 0].max()), float(R[:, 0].min())
    na, pw, crown = gh.get("n_across", 14), gh.get("crown_pow", 3.0), gh["crown"]
    arcs = []
    for i in range(ns):
        a = V[-1][i]; b = V[-1][(ncol - i) % ncol]
        if i == 0 or i == ns - 1:
            arcs.append([a] * (na + 1)); continue
        xi, yi, zi = R[i, 0], abs(R[i, 1]), float(full[-1, i, 2])
        fx = float(smoothstep(0, gh.get("crown_wf", 0.35), xf_e - xi) * smoothstep(0, gh.get("crown_wr", 0.3), xi - xr_e))
        row = [a]
        for j in range(1, na):
            y = yi * (1 - 2 * j / na)
            row.append(bm.verts.new((xi, y, zi + crown * fx * (1 - abs(y / yi) ** pw))))
        row.append(b)
        arcs.append(row)
    for i in range(ns - 1):
        for j in range(na):
            vs = [arcs[i][j], arcs[i][j + 1], arcs[i + 1][j + 1], arcs[i + 1][j]]
            uniq = []
            for v in vs:
                if v not in uniq:
                    uniq.append(v)
            if len(uniq) >= 3:
                try:
                    kinds.append((bm.faces.new(uniq), "body"))
                except ValueError:
                    pass
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.normal_update()
    side = [f for f, k in kinds if f.is_valid and abs(f.calc_center_median().y) > 0.5 and abs(f.normal.y) > 0.5]
    if side and sum(1 for f in side if f.normal.y * f.calc_center_median().y < 0) > len(side) / 2:
        bmesh.ops.reverse_faces(bm, faces=bm.faces)
        bm.normal_update()
    bm.faces.index_update()
    groups = {}
    for f, k in kinds:
        groups.setdefault(k, set()).add(f.index)
    out = []
    for k, idx in groups.items():
        b2 = bm.copy(); b2.faces.ensure_lookup_table()
        bmesh.ops.delete(b2, geom=[f for f in b2.faces if f.index not in idx], context="FACES")
        me = bpy.data.meshes.new("gh_" + k); b2.to_mesh(me); b2.free()
        c, key = GH_CLS[k]
        out.append(ctx.cellify(L.link(bpy.data.objects.new("gh_" + k, me)), c, key))
        if k == "glass":
            b3 = bmesh.new(); b3.from_mesh(me); b3.normal_update()
            for v in b3.verts:
                v.co = v.co - v.normal * gh.get("backing", 0.05)
            me3 = bpy.data.meshes.new("gh_backing"); b3.to_mesh(me3); b3.free()
            out.append(ctx.cellify(L.link(bpy.data.objects.new("gh_backing", me3)), PLAST, "interior"))
    bm.free()
    return out, full


GH_CLS = {"body": (BODY, "paint"), "glass": (GLASS, "glass"), "black": (PLAST, "gloss_black"),
          "trim": (PLAST, "matte_black")}


def gh_classify(r, nt, s0, s1, q, gh):
    """r: band quad row (-1 = skirt, >= nt-1 roof cap); s0/s1: segment ids of the quad's two columns"""
    if r < 0:
        return "body"
    t = (r + 0.5) / (nt - 1)
    if s0 != s1:
        return gh["pillar"].get((min(s0, s1), max(s0, s1)), "body")
    lo, hi = gh["glass_t"].get(s0, (2, 2))
    if lo <= t <= hi:
        y = float(np.abs(q[:, :, 1]).mean())
        if s0 in gh.get("glass_ymax", {}) and y > gh["glass_ymax"][s0]:
            return "body"
        return "glass"
    fr = gh.get("frame", 0.0)
    if fr and lo - fr <= t <= hi + fr:
        return gh.get("frame_cls", "black")
    return "body"


def is_mirror(o):
    a = get_co(o)
    if not len(a):
        return False
    lo, hi = a.min(0), a.max(0)
    return np.abs(a[:, 1]).max() > 0.985 and lo[2] > 0.85 and 0.6 < (lo[0] + hi[0]) / 2 < 1.3


def belt_fn(gh):
    b = smooth_curve(gh["belt"])
    xc = gh["x_cowl"]
    return b, (lambda x: b(x) + np.maximum(0.0, np.asarray(x) - xc) * 12.0)


# ------------------------------------------------------------------------------------------------ estate
GH_ESTATE = dict(
    x_cowl=0.93, cowl_bulge=0.03, x_polar=-1.88, x_tail=-2.3, inset=0.004, y_key=0.48,
    belt=[(1.2, 0.975), (0.93, 0.975), (0.0, 1.012), (-1.0, 1.05), (-1.7, 1.065), (-2.1, 1.05), (-2.5, 1.03)],
    keys_base=[-0.08, -1.07], keys_roof=[-0.17, -1.13],
    x_roof_f=0.30, x_roof_r=-2.13, roof_corner=0.16, roof_bulge=0.03, roof_bulge_r=0.02,
    roof_w=[(0.4, 0.60), (-1.0, 0.615), (-2.2, 0.58)],
    roof_edge_z=[(0.4, 1.375), (-0.5, 1.39), (-1.8, 1.385), (-2.2, 1.37)],
    n_seg=[16, 20, 18, 16, 8, 12], n_rows=16, n_rings=7, crown=0.055, crown_w=0.35,
    bulge=[0.035, 0.012, 0.012, 0.012, 0.02, 0.03], t_pow=1.0,
    glass_t={0: (0.04, 0.95), 1: (0.08, 0.9), 2: (0.08, 0.9), 3: (0.08, 0.88), 5: (0.14, 0.9)},
    pillar={(0, 1): "body", (1, 2): "black", (2, 3): "black", (3, 4): "body", (4, 5): "body"},
    frame=0.035, frame_cls="black", backing=0.05,
    lamps_back=[([(0.30, 0.99), (0.78, 0.99), (0.86, 0.95), (0.80, 0.905), (0.32, 0.915)], "tail_red", 0.006),
                ([(0.31, 0.975), (0.42, 0.975), (0.42, 0.925), (0.32, 0.93)], "reverse", 0.009)],
    bar_back=[([(-0.30, 0.975), (0.30, 0.975), (0.30, 0.955), (-0.30, 0.955)], "tail_dark", 0.006)],
    lamps_side=[([(-2.36, 0.99), (-2.12, 0.99), (-2.16, 0.95), (-2.36, 0.92)], "tail_red", 0.006)],
    plate=[(-0.26, 0.755), (0.26, 0.755), (0.26, 0.645), (-0.26, 0.645)],
    rails=(0.05, -1.95, 0.50, 0.035, 0.011, "rail_dark"))


def estate(obs, mats, cell_uv, cfg):
    ctx = Ctx(obs, mats, cell_uv)
    gh = dict(GH_ESTATE); gh.update(cfg.get("gh", {}))
    cents, wg = wheel_groups(obs)
    keep = set(wg) | {o.name for o in obs if is_mirror(o)}
    belt, belt_cut = belt_fn(gh)
    obs = cut_above(obs, belt_cut, keep)
    if os.environ.get("GHDBG"):
        for o in obs:
            a = get_co(o)
            m = (a[:, 0] > 0.8) & (a[:, 0] < 1.25) & (a[:, 2] > belt(a[:, 0]) + 0.03)
            if m.any():
                print("GHDBG above-belt near cowl:", o.name, int(m.sum()), a[m].min(0).round(3), a[m].max(0).round(3))
    bvh = bvh_of(obs, skip=keep)
    ctx.obs = obs
    greenhouse(ctx, bvh, belt, gh)
    rear_details(ctx, obs, keep, gh)
    return obs + ctx.new


def rear_details(ctx, obs, keep, gh):
    """tail lamps (rear face + wrap onto the flank), light bar, reverse lamps, blank plate, roof rails"""
    bvh2 = bvh_of(obs + ctx.new, skip=keep)
    for poly, key, off in gh.get("lamps_back", []):
        for sy in (1, -1):
            panel(ctx, "lampB", [(u * sy, v) for u, v in poly], "x", -1, bvh2, off, LIGHT, key, res=0.015)
    for poly, key, off in gh.get("bar_back", []):
        panel(ctx, "lampBar", poly, "x", -1, bvh2, off, LIGHT, key, res=0.015)
    for poly, key, off in gh.get("lamps_side", []):
        panels_lr(ctx, "lampS", poly, bvh2, off, LIGHT, key, res=0.015)
    if gh.get("plate"):
        panel(ctx, "plate", gh["plate"], "x", -1, bvh2, 0.012, PLAST, "plate", res=0.02)
    if gh.get("rails"):
        x0, x1, y, lift, r, key = gh["rails"]
        roof_rails(ctx, bvh2, x0, x1, y, lift, r, WHEEL, key)


# ------------------------------------------------------------------------------------------------ SUV
GH_SUV = dict(
    x_cowl=0.95, cowl_bulge=0.03, x_polar=-1.95, x_tail=-2.3, inset=0.004, y_key=0.5,
    belt=[(1.3, 1.15), (0.95, 1.15), (0.0, 1.17), (-1.0, 1.195), (-1.9, 1.205), (-2.5, 1.19)],
    keys_base=[-0.08, -1.07], keys_roof=[-0.12, -1.11],
    x_roof_f=0.40, x_roof_r=-2.21, roof_corner=0.12, roof_bulge=0.03, roof_bulge_r=0.015,
    roof_w=[(0.5, 0.66), (-1.0, 0.69), (-2.3, 0.66)],
    roof_edge_z=[(0.5, 1.615), (-0.5, 1.632), (-1.8, 1.628), (-2.3, 1.615)],
    n_seg=[16, 20, 18, 16, 8, 12], n_rows=16, crown=0.045, crown_pow=3.5, crown_wf=0.3, crown_wr=0.2,
    bulge=[0.03, 0.01, 0.01, 0.01, 0.02, 0.025], t_pow=1.0,
    glass_t={0: (0.04, 0.95), 1: (0.07, 0.91), 2: (0.07, 0.91), 3: (0.07, 0.89), 5: (0.2, 0.9)},
    pillar={(0, 1): "black", (1, 2): "black", (2, 3): "black", (3, 4): "body", (4, 5): "body"},
    frame=0.03, frame_cls="black", backing=0.06,
    lamps_back=[([(0.30, 1.17), (0.80, 1.17), (0.87, 1.12), (0.82, 1.06), (0.32, 1.075)], "tail_red", 0.006),
                ([(0.31, 1.155), (0.43, 1.155), (0.43, 1.09), (0.32, 1.095)], "reverse", 0.009)],
    bar_back=[([(-0.30, 1.155), (0.30, 1.155), (0.30, 1.13), (-0.30, 1.13)], "tail_dark", 0.006)],
    lamps_side=[([(-2.37, 1.17), (-2.10, 1.17), (-2.14, 1.12), (-2.37, 1.08)], "tail_red", 0.006)],
    plate=[(-0.26, 0.92), (0.26, 0.92), (0.26, 0.81), (-0.26, 0.81)],
    rails=(0.15, -2.0, 0.56, 0.045, 0.014, "rail"))

SUV_BODY = dict(wheel_scale=1.09, lower=0.075, lower_z=(0.66, 1.0), ride=0.10,
                nose=0.07, nose_x=(1.15, 2.3), nose_z=(0.45, 0.95), tail=0.05, tail_x=(-1.5, -2.35), tail_z=(0.45, 0.95),
                arch_push=0.0, arch_r=(0.40, 0.62), arch_c=0.44, arch_w=0.07)


def suv(obs, mats, cell_uv, cfg):
    ctx = Ctx(obs, mats, cell_uv)
    gh = dict(GH_SUV); gh.update(cfg.get("gh", {}))
    pb = dict(SUV_BODY); pb.update(cfg.get("body", {}))
    cents, wg = wheel_groups(obs)
    # bigger wheels: scale each wheel group about its centre, keep it on the ground
    f = pb["wheel_scale"]
    newc = []
    for i, (c, r) in enumerate(cents):
        M = (Matrix.Translation(Vector((c[0], c[1], r * f))) @ Matrix.Diagonal((f, 1.0, f, 1)) @
             Matrix.Translation(Vector((-c[0], -c[1], -c[2]))))
        for o in obs:
            if wg.get(o.name) == i:
                o.data.transform(M); o.data.update()
        newc.append((c[0], r * f))
    # body: taller doors (stretch 0.32..0.95), raised nose / tail, ride height, wheel arches pushed open
    def fn(a):
        x, y, z = a[:, 0], a[:, 1], a[:, 2]
        z1 = z + pb["lower"] * smoothstep(pb["lower_z"][0], pb["lower_z"][1], z)
        z1 = z1 + pb["nose"] * smoothstep(pb["nose_x"][0], pb["nose_x"][1], x) * smoothstep(pb["nose_z"][0], pb["nose_z"][1], z)
        z1 = z1 + pb["tail"] * smoothstep(pb["tail_x"][0], pb["tail_x"][1], x) * smoothstep(pb["tail_z"][0], pb["tail_z"][1], z)
        z1 = z1 + pb["ride"]
        x2, z2 = x.copy(), z1.copy()
        for xw, zw in newc:
            dx, dz = x - xw, z1 - zw
            d = np.maximum(np.hypot(dx, dz), 1e-6)
            w = pb["arch_push"] * (1 - smoothstep(pb["arch_r"][0], pb["arch_r"][1], d)) * smoothstep(0.45, 0.6, np.abs(y))
            x2 = x2 + dx / d * w; z2 = z2 + dz / d * w
        return np.stack([x2, y, z2], 1)
    deform_all(obs, fn, skip=set(wg))
    keep = set(wg) | {o.name for o in obs if is_mirror_suv(o)}
    belt, belt_cut = belt_fn(gh)
    obs = cut_above(obs, belt_cut, keep)
    bvh = bvh_of(obs, skip=keep)
    ctx.obs = obs
    greenhouse(ctx, bvh, belt, gh)
    cladding(ctx, obs, keep, newc, gh, pb)
    rear_details(ctx, obs, keep, gh)
    return obs + ctx.new


def is_mirror_suv(o):
    a = get_co(o)
    if not len(a):
        return False
    lo, hi = a.min(0), a.max(0)
    return np.abs(a[:, 1]).max() > 0.985 and lo[2] > 0.95 and 0.6 < (lo[0] + hi[0]) / 2 < 1.3


def cladding(ctx, obs, keep, wheels, gh, pb):
    """matte black plastic arch flares, sill strips, lower bumper cladding, silver skid plates"""
    bvh = bvh_of(obs, skip=keep)
    for k, (xw, zw) in enumerate(wheels):
        arch(ctx, "arch%d" % k, xw, pb["arch_c"], pb["arch_w"], -14, 194, bvh, 0.012, PLAST, "matte_black", n=44)
    xf, xr = max(w[0] for w in wheels), min(w[0] for w in wheels)
    rr = wheels[0][1] + 0.1
    sill = [(xr + rr, 0.42), (xf - rr, 0.42), (xf - rr, 0.05), (xr + rr, 0.05)]
    panels_lr(ctx, "sill", sill, bvh, 0.012, PLAST, "matte_black", res=0.03)
    # front / rear lower bumper cladding (projected along x) and skid plates
    for sgn, nm in ((1, "front"), (-1, "rear")):
        zt = 0.43 if sgn > 0 else 0.47
        panel(ctx, "bump_" + nm, [(-0.78, zt), (0.78, zt), (0.78, 0.05), (-0.78, 0.05)], "x", sgn, bvh, 0.010, PLAST,
              "matte_black", res=0.03)
        bvh2 = bvh_of(obs + ctx.new, skip=keep)
        panel(ctx, "skid_" + nm, [(-0.42, zt - 0.05), (0.42, zt - 0.05), (0.36, 0.25), (-0.36, 0.25)], "x", sgn, bvh2,
              0.006, PLAST, "skid", res=0.03)


DERIVE = {"estate": estate, "suv": suv}


def cells(cfg):
    """extra palette cells (class, key, sRGB colour, roughness, metallic) the derived parts use"""
    paint = tuple(L_srgb(c) for c in cfg["paint"])
    return [(BODY, "paint", paint, 0.3, 0.0),
            (PLAST, "gloss_black", (0.018, 0.018, 0.02), 0.08, 0.0),
            (PLAST, "matte_black", (0.045, 0.045, 0.047), 0.75, 0.0),
            (PLAST, "plate", (0.80, 0.80, 0.78), 0.45, 0.0),
            (PLAST, "skid", (0.42, 0.43, 0.44), 0.4, 0.0),
            (PLAST, "interior", (0.035, 0.035, 0.038), 0.8, 0.0),
            (LIGHT, "tail_red", (0.62, 0.02, 0.02), 0.12, 0.0),
            (LIGHT, "tail_dark", (0.20, 0.01, 0.012), 0.08, 0.0),
            (LIGHT, "reverse", (0.85, 0.85, 0.85), 0.08, 0.0),
            (WHEEL, "rail", (0.55, 0.56, 0.58), 0.3, 1.0),
            (WHEEL, "rail_dark", (0.08, 0.08, 0.085), 0.35, 1.0)]


def L_srgb(c):
    c = max(0.0, min(1.0, c))
    return 12.92 * c if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055
