# LOOK (wave 5): hair cards grown over a MakeHuman hair proxy (the proxy is only the guide + an inset opaque scalp shell).
# Strand-card polylines follow the proxy surface (gravity + radial flow), then become width-tapered quad strips whose UVs
# address the procedural strand atlas (gen_hair_atlas.py): column 0 straight / 1 wavy / 2 coily, 3 = opaque scalp fill.
import bpy, bmesh, math, random
from mathutils import Vector
from mathutils.bvhtree import BVHTree

COLW = 0.125


def cardify(obj, style, seed, log=print):
    me = obj.data
    rng = random.Random(seed)
    bmg = bmesh.new(); bmg.from_mesh(me)
    bmg.faces.ensure_lookup_table()
    tree = BVHTree.FromBMesh(bmg)
    zs = [v.co.z for v in bmg.verts]
    cen = sum((v.co for v in bmg.verts), Vector()) / len(bmg.verts)
    ztop, zbot = max(zs), min(zs)
    area = sum(f.calc_area() for f in bmg.faces)
    flow = style.get("flow", "short")
    L = style.get("length_cm", 8.0) / 100.0
    col = style.get("col", 0)
    step = style.get("step_cm", 1.1) / 100.0
    spacing = style.get("spacing_cm", 1.15) / 100.0
    width = style.get("width_cm", 2.2) / 100.0
    maxn = style.get("max_cards", 1300)
    n_roots = min(maxn, int(area / (spacing * spacing) * 0.55 * style.get("density", 1.0)))
    # area weighted root samples
    faces = list(bmg.faces)
    cum = []; t = 0.0
    for f in faces:
        t += f.calc_area(); cum.append(t)
    import bisect
    back = Vector((0, 1, 0))
    gravity = Vector((0, 0, -1))
    roots = []
    for _ in range(n_roots):
        f = faces[min(len(faces) - 1, bisect.bisect_left(cum, rng.uniform(0, t)))]
        vs = [v.co for v in f.verts]
        a, b = rng.random(), rng.random()
        if a + b > 1: a, b = 1 - a, 1 - b
        p = vs[0] + (vs[1] - vs[0]) * a + (vs[2] - vs[0]) * b
        roots.append((p, f.normal.copy()))
    nb = bmesh.new()
    uvl = nb.loops.layers.uv.new("UVMap"); uvl2 = nb.loops.layers.uv.new("UVTex")
    nl = nb.verts.layers.float_vector.new("brh_nrm")
    ncards = 0
    for p0, n0 in roots:
        pts = [p0]; p = p0.copy(); n = n0.copy(); travelled = 0.0
        seg_len = L * rng.uniform(0.6, 1.2)
        swirl = 0.25 + rng.uniform(-0.05, 0.05)
        for k in range(int(seg_len / step) + 1):
            rh = Vector((p.x - cen.x, p.y - cen.y, 0)); rh = rh.normalized() if rh.length > 1e-6 else Vector((0, 0, 0))
            if flow == "afro":
                d = rh * 0.9 + gravity * 0.25 + Vector((rng.uniform(-1, 1), rng.uniform(-1, 1), rng.uniform(-1, 1))) * 0.5
            elif flow == "ponytail":
                d = gravity * 1.0 + back * 0.8 * max(0.0, (p.z - (ztop - 0.12)) / 0.12) + rh * 0.35
            else:  # short / bob: fall with gravity, radiate from the crown where the surface is flat
                d = gravity * 1.0 + rh * 0.8 + Vector((0, -0.25, 0))
            d = d + n.cross(gravity) * swirl * 0.3
            d = d - n * d.dot(n)
            if d.length < 1e-6:
                break
            d.normalize()
            q = p + d * step
            hit = tree.find_nearest(q)
            if hit[0] is None:
                break
            moved = (hit[0] - p).length
            if moved < step * 0.3:
                break  # reached the proxy's boundary (hairline / nape / end of the style)
            p = hit[0].copy(); n = hit[1].copy()
            lift = rng.uniform(0.0, 0.006) + 0.004 * (k / max(1, int(seg_len / step)))  # tips stand off a little: layered look
            pts.append(p + n * (0.002 + lift))
        if len(pts) < 3:
            continue
        # strip
        w0 = width * rng.uniform(0.6, 1.5)
        cidx = col if col != "mix" else rng.choice([0, 1])
        if isinstance(col, (list, tuple)):
            cidx = rng.choice(col)
        u0 = cidx * COLW + 0.012; u1 = (cidx + 1) * COLW - 0.012
        if rng.random() < 0.5:
            u0, u1 = u1, u0   # mirror half of the cards: breaks the repeat of the atlas
        vshift = rng.uniform(0.0, 0.04)
        rows = []
        for i, pt in enumerate(pts):
            tdir = (pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)])
            if tdir.length < 1e-9:
                tdir = gravity
            tdir.normalize()
            nn = tree.find_nearest(pt)[1] if i else n0
            across = tdir.cross(nn)
            if across.length < 1e-6:
                across = tdir.cross(Vector((0, 1, 0)))
            across.normalize()
            tt = i / (len(pts) - 1)
            w = w0 * (1.0 - 0.55 * tt ** 2) * 0.5
            va = nb.verts.new(pt - across * w); vb = nb.verts.new(pt + across * w)
            va[nl] = nn; vb[nl] = nn   # smooth, coherent shading from the guide surface (no per-card facets)
            rows.append((va, vb, tt))
        for (a0, b0, t0), (a1, b1, t1) in zip(rows[:-1], rows[1:]):
            f = nb.faces.new((a0, b0, b1, a1))
            for lp, (u, v) in zip(f.loops, ((u0, t0), (u1, t0), (u1, t1), (u0, t1))):
                lp[uvl].uv = (u, vshift + v * (0.96 - vshift)); lp[uvl2].uv = (u, vshift + v * (0.96 - vshift))
        ncards += 1
    log("hair cards:", ncards, "tris", len(nb.faces) * 2, "flow", flow, "area_cm2 %.0f" % (area * 1e4))
    # opaque scalp shell = the proxy, inset 4 mm, all UVs in the solid column
    shell_off = style.get("shell_cm", 0.45) / 100.0
    bmg.verts.ensure_lookup_table()
    for v in bmg.verts:
        v.co -= v.normal * shell_off
    sh_uv = bmg.loops.layers.uv.verify() if bmg.loops.layers.uv.active is None else None
    for l in (list(bmg.loops.layers.uv.values())):
        pass
    # shell keeps the proxy's own UV, mapped into the painted-texture region of the atlas (x 1792..3840 of 4096)
    src = bmg.loops.layers.uv.active or bmg.loops.layers.uv.verify()
    olduv = {}
    for f in bmg.faces:
        for lp in f.loops:
            olduv[lp.index] = tuple(lp[src].uv)
    for nm in list(bmg.loops.layers.uv.keys()):
        bmg.loops.layers.uv.remove(bmg.loops.layers.uv[nm])
    s0 = bmg.loops.layers.uv.new("UVMap"); s1 = bmg.loops.layers.uv.new("UVTex")
    for f in bmg.faces:
        for lp in f.loops:
            u, v = olduv[lp.index]
            uu = 0.4375 + 0.5 * min(max(u, 0.0), 1.0); vv = min(max(v, 0.0), 1.0)
            lp[s0].uv = (uu, vv); lp[s1].uv = (uu, vv)
    # merge cards into the shell mesh
    nm_ = bpy.data.meshes.new("cards"); nb.to_mesh(nm_); nb.free()
    bmg.to_mesh(me); bmg.free()
    tmp = bpy.data.objects.new("cards_tmp", nm_)
    bpy.context.scene.collection.objects.link(tmp)
    return tmp
