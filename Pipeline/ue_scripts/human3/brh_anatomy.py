# HUMANASSET: generated internal anatomy (CC0, built from simple primitives placed by anatomical landmarks of each body):
# brain + brainstem, spinal cord, airway, heart, lungs, liver, spleen, kidneys, stomach, bowel, bladder, aorta / vena cava /
# carotids / jugulars / subclavian-axillary-brachial-radial-ulnar / iliac-femoral-popliteal-tibial vessels, skeleton (skull,
# vertebrae, ribs, sternum, clavicles, scapulae, pelvis, long bones). Two outputs per variant:
#  - a skinned mesh (one material slot per tissue: anat_<tissue>), hidden in normal play (X-ray / viscera chunks / debug),
#  - anatomy_primitives.json: the same structures as ellipsoids / capsules in UE bone-local reference-pose space (cm), for a
#    CPU ray-vs-tissue integrator (WOUND). Every placement is "(design)" geometry from standard adult proportions (sizes in
#    the ranges of Gray's Anatomy 41st ed.), scaled by stature; nothing is scanned or copied from an anatomy dataset.
import math, json
import bpy, bmesh
from mathutils import Matrix, Vector
from mathutils.kdtree import KDTree
import brh_post as BP


def torso_section(skin_pts, z, band=0.012, xmax=0.04):
    """front (min y), back (max y) at the midline and half width at height z (Blender m)."""
    ys = [p.y for p in skin_pts if abs(p.z - z) < band and abs(p.x) < xmax]
    if len(ys) < 2:
        ys = [p.y for p in skin_pts if abs(p.z - z) < band * 3 and abs(p.x) < xmax * 2]
    F, B = min(ys), max(ys)
    mid = (F + B) * 0.5
    xs = [abs(p.x) for p in skin_pts if abs(p.z - z) < band and abs(p.y - mid) < 0.06]
    return F, B, (max(xs) if xs else 0.15)


def build(ALL, arm, FR, P, height, sex, fsec):
    me = ALL.data
    slots = [m.name for m in me.materials]
    skin_v = set()
    vsec = {}
    for p, s in zip(me.polygons, fsec):
        if slots[p.material_index] == "skin":
            for vi in p.vertices:
                skin_v.add(vi)
                vsec.setdefault(vi, s)
    torso_pts = [me.vertices[i].co.copy() for i in skin_v if vsec[i] in ("torso", "head")]
    neck_pts = [me.vertices[i].co.copy() for i in skin_v if vsec[i] == "torso"]  # no chin / jaw
    H = height
    s = H / 1.75
    fs = 0.92 if sex == "female" else 1.0
    so = s * fs  # organ scale
    X = Vector((1, 0, 0)); Y = Vector((0, 1, 0)); Z = Vector((0, 0, 1))
    # vertical landmarks as fractions of stature (feet at z = 0): Drillis & Contini (1966) segment proportions as tabulated in
    # Winter (2009) Biomechanics and Motor Control of Human Movement, Fig. 4.1 (shoulder 0.818 H, chest / nipple 4th ICS
    # 0.720 H, hip 0.530 H), vertebral levels from standard surface anatomy (xiphisternum ~T9 0.70 H, L1-L2 ~0.62 H,
    # umbilicus ~L3-L4 0.60 H, L4 aortic bifurcation 0.57 H, pubic symphysis 0.51 H). Cross-checked with WOUND's anatomy map.
    zssn = (P["clavicle_l"].z + P["clavicle_r"].z) * 0.5
    zxi = 0.700 * H
    znav = 0.600 * H
    zpub = 0.510 * H

    def sec(z):
        return torso_section(torso_pts, z)

    def col_y(z, k):  # point at fraction k of the depth from the back
        F, B, W = sec(z)
        return B - k * (B - F)
    # vertebral column centreline (vertebral bodies) and canal (cord): fractions of the local depth from the back
    levels = []
    zc1 = P["head"].z
    zc7 = P["neck_01"].z
    zt12 = 0.645 * H
    zl5 = 0.555 * H
    for z in [zc1 + 0.01, (zc1 + zc7) / 2, zc7] + [zc7 - (zc7 - zt12) * t / 6 for t in range(1, 7)] + [zt12 - (zt12 - zl5) * t / 4 for t in range(1, 5)] + [zpub + 0.02 * H]:
        k = 0.42 if z > zc7 - 0.005 else (0.27 if z > zt12 - 0.005 else 0.36)
        kc = k - (0.11 if z > zc7 - 0.005 else 0.12)
        levels.append((z, col_y(z, k), col_y(z, kc)))
    S = []  # structures: dict(name, tissue, kind: ellipsoid|tube, ...)

    def ell(name, tissue, c, radii, axes=(X, Y, Z)):
        S.append({"name": name, "tissue": tissue, "kind": "ellipsoid", "c": c.copy(), "r": tuple(radii), "axes": [a.normalized() for a in axes]})

    def tube(name, tissue, pts, radii):
        if isinstance(radii, (int, float)):
            radii = [radii] * len(pts)
        S.append({"name": name, "tissue": tissue, "kind": "tube", "pts": [p.copy() for p in pts], "r": list(radii)})

    # ---- CNS
    hc = P["head"] + Vector((0, -0.012 * s, 0.075 * s))
    ell("brain", "brain", hc, (0.068 * s, 0.083 * s, 0.062 * s))
    ell("skull", "bone", hc + Vector((0, 0, 0.004 * s)), (0.076 * s, 0.093 * s, 0.072 * s))
    canal = [Vector((0, l[2], l[0])) for l in levels]
    cord_end = [i for i, l in enumerate(levels) if l[0] >= zt12 - 0.035 * H]
    tube("brainstem", "brain", [P["head"] + Vector((0, 0.005, 0.045 * s)), Vector((0, levels[0][2], levels[0][0]))], 0.012 * s)
    tube("spinal_cord", "cord", canal[:max(cord_end) + 1], 0.0055)
    tube("cauda_equina", "cord", canal[max(cord_end):], 0.004)
    body = [Vector((0, l[1], l[0])) for l in levels]
    vr = [0.008 if l[0] > zc7 else (0.014 if l[0] > zt12 else 0.02) for l in levels]
    tube("vertebral_column", "bone", body, [r * s for r in vr])
    # ---- airway / gut tube
    zneck = (P["neck_01"].z + P["neck_02"].z) * 0.5
    Fn, Bn, Wn = torso_section(neck_pts, zneck)
    tz = [zneck, zc7, zssn - 0.01 * H, zssn - 0.045 * H]
    tr = [Vector((0, Fn + 0.022 * s, tz[0])), Vector((0, col_y(zc7, 0.78), zc7)), Vector((0, col_y(tz[2], 0.62), tz[2])), Vector((0, col_y(tz[3], 0.55), tz[3]))]
    tube("trachea", "airway", tr, 0.009 * s)
    car = tr[-1]
    for side, sg in (("l", 1), ("r", -1)):
        tube("bronchus_" + side, "airway", [car, car + Vector((sg * 0.03 * s, 0.01 * s, -0.025 * s))], 0.006 * s)
    es = [t + Vector((0, 0.012 * s, 0)) for t in tr[:-1]] + [Vector((0.005, col_y(zxi, 0.45), zxi)), Vector((0.03 * s, col_y(zxi - 0.02 * H, 0.55), zxi - 0.02 * H))]
    tube("esophagus", "esophagus", es, 0.007 * s)
    # ---- thorax organs
    zh = 0.720 * H  # heart centre at the 4th intercostal space
    F, B, W = sec(zh)
    heart_c = Vector((0.018 * H, F + 0.36 * (B - F), zh))
    hax = Vector((0.55, -0.45, -0.6)).normalized()
    hb = hax.cross(Z).normalized(); hcx = hax.cross(hb)
    ell("heart", "heart", heart_c, (0.062 * so, 0.045 * so, 0.04 * so), (hax, hb, hcx))
    zl = 0.745 * H  # lung centre (apex ~0.82 H, base ~0.67 H)
    F, B, W = sec(zl)
    for side, sg in (("l", 1), ("r", -1)):
        ell("lung_" + side, "lung", Vector((sg * 0.6 * W, (F + B) * 0.5 + 0.006, zl)), (0.38 * W, 0.44 * (B - F), 0.125 * so * (1.0 if side == "r" else 0.95)))
    # ---- abdomen
    zlv = 0.665 * H  # liver / spleen / stomach (T10-T12)
    F, B, W = sec(zlv)
    ell("liver", "liver", Vector((-0.38 * W, F + 0.47 * (B - F), zlv)), (0.6 * W, 0.36 * (B - F), 0.07 * so))
    ell("spleen", "spleen", Vector((0.6 * W, B - 0.3 * (B - F), zlv + 0.01 * H)), (0.18 * W, 0.2 * (B - F), 0.055 * so))
    ell("stomach", "stomach", Vector((0.3 * W, F + 0.33 * (B - F), 0.665 * H)), (0.3 * W, 0.22 * (B - F), 0.05 * so))
    zk = 0.625 * H  # kidneys at L1-L2 (right one ~1.5 cm lower)
    F, B, W = sec(zk)
    for side, sg, dz in (("l", 1, 0.0), ("r", -1, -0.015)):
        ell("kidney_" + side, "kidney", Vector((sg * 0.35 * W, B - 0.28 * (B - F), zk + dz)), (0.03 * so, 0.025 * so, 0.055 * so))
    zb = 0.560 * H  # small bowel mass below the umbilicus
    F, B, W = sec(zb)
    ell("bowel", "bowel", Vector((0, F + 0.36 * (B - F), zb)), (0.7 * W, 0.3 * (B - F), 0.1 * so))
    F, B, W = sec(0.515 * H)
    ell("bladder", "bladder", Vector((0, F + 0.25 * (B - F), 0.515 * H)), (0.04 * so, 0.035 * so, 0.03 * so))
    # ---- skeleton (trunk)
    F, B, W = sec(zssn - 0.05 * H)
    tube("sternum", "bone", [Vector((0, sec(zssn - 0.005)[0] + 0.012 * s, zssn - 0.005)), Vector((0, sec(zxi)[0] + 0.014 * s, zxi))], 0.011 * s)
    zt1 = zc7 - 0.012 * H
    for i in range(1, 13):
        zr = zt1 - (zt1 - zt12) * (i - 1) / 11.0
        F, B, W = sec(zr)
        a = max(0.04, W - 0.016 * s); b = 0.5 * (B - F) - 0.013 * s; cy = (F + B) * 0.5
        th_end = math.pi - (0.32 if i <= 7 else (0.9 if i <= 10 else 2.0))
        drop = 0.045 * H * (0.6 + 0.4 * i / 12.0)
        for side, sg in (("l", 1), ("r", -1)):
            pts = []
            for t in range(9):
                th = 0.12 + (th_end - 0.12) * t / 8.0
                pts.append(Vector((sg * a * math.sin(th), cy + b * math.cos(th), zr - drop * (th / math.pi) ** 1.3)))
            tube("rib%02d_%s" % (i, side), "bone", pts, 0.0055 * s)
    for side, sg in (("l", 1), ("r", -1)):
        acr = P["upperarm_" + side] + Vector((0, 0, 0.025 * s))
        tube("clavicle_" + side, "bone", [Vector((sg * 0.015, sec(zssn)[0] + 0.015 * s, zssn)), (Vector((sg * 0.015, 0, zssn)) + acr) * 0.5 + Vector((0, -0.01, 0.01)), acr], 0.008 * s)
        Fs, Bs, Ws = sec(zc7 - 0.06 * H)
        ell("scapula_" + side, "bone", Vector((sg * 0.55 * Ws, Bs - 0.03 * s, zc7 - 0.06 * H)), (0.05 * s, 0.012 * s, 0.075 * s))
        hip = P["thigh_" + side]
        ell("ilium_" + side, "bone", hip + Vector((sg * 0.03 * s, 0.03 * s, 0.07 * s)), (0.06 * s, 0.03 * s, 0.07 * s))
    ell("sacrum", "bone", Vector((0, col_y(0.545 * H, 0.15), 0.545 * H)), (0.045 * s, 0.025 * s, 0.06 * s))
    # ---- limb bones
    for side, sg in (("l", 1), ("r", -1)):
        U, Lw, Hd = P["upperarm_" + side], P["lowerarm_" + side], P["hand_" + side]
        tube("humerus_" + side, "bone", [U, Lw], 0.0115 * s)
        lat = (Lw - U).cross(Hd - Lw)
        lat = lat.normalized() if lat.length > 1e-6 else Vector((0, 1, 0))
        fw = (Hd - Lw).normalized(); side_v = fw.cross(lat).normalized()
        tube("radius_" + side, "bone", [Lw + side_v * 0.01, Hd + side_v * 0.012], 0.0075 * s)
        tube("ulna_" + side, "bone", [Lw - side_v * 0.012, Hd - side_v * 0.01], 0.0065 * s)
        T, C, Ft, Bl = P["thigh_" + side], P["calf_" + side], P["foot_" + side], P["ball_" + side]
        tube("femur_" + side, "bone", [T, C], 0.0145 * s)
        tube("tibia_" + side, "bone", [C + Vector((0, -0.005, 0)), Ft + Vector((0, -0.003, 0.01))], 0.0135 * s)
        tube("fibula_" + side, "bone", [C + Vector((sg * 0.022, 0.012, -0.03)), Ft + Vector((sg * 0.022, 0.01, 0.0))], 0.006 * s)
        tube("foot_bones_" + side, "bone", [Ft, Bl], 0.015 * s)
    # ---- vessels
    F, B, W = sec(zxi + 0.02 * H)
    vf = levels  # (z, body y, canal y)

    def spine_front(z, dx):
        # point just anterior-left/right of the vertebral bodies at height z
        best = min(vf, key=lambda l: abs(l[0] - z))
        return Vector((dx, best[1] - 0.025 * s, z))
    arch = Vector((0.006, (heart_c.y + spine_front(zssn - 0.02 * H, 0).y) * 0.5, zssn - 0.012 * H))
    aorta = [heart_c + Vector((-0.008, -0.01, 0.03 * s)), Vector((0.0, heart_c.y - 0.005, zssn - 0.03 * H)), arch,
             spine_front(zssn - 0.035 * H, 0.015)] + [spine_front(z, 0.014) for z in (zxi + 0.03 * H, zxi, 0.635 * H, 0.570 * H)]
    tube("aorta", "artery", aorta, [0.015 * s, 0.015 * s, 0.014 * s, 0.013 * s, 0.012 * s, 0.011 * s, 0.01 * s, 0.009 * s])
    ivc = [heart_c + Vector((-0.03 * s, 0.005, -0.02 * s))] + [spine_front(z, -0.02) for z in (zxi, 0.635 * H, 0.565 * H)]
    tube("vena_cava_inf", "vein", ivc, 0.012 * s)
    tube("vena_cava_sup", "vein", [heart_c + Vector((-0.025 * s, 0.0, 0.03 * s)), Vector((-0.02 * s, heart_c.y + 0.005, zssn - 0.01 * H))], 0.01 * s)
    bif = aorta[-1]
    for side, sg in (("l", 1), ("r", -1)):
        hip = P["thigh_" + side]; knee = P["calf_" + side]; ank = P["foot_" + side]
        Fh, Bh, Wh = sec(hip.z + 0.02)
        ing = Vector((hip.x - sg * 0.015 * s, Fh + 0.035 * s, hip.z + 0.015 * s))
        thigh_ax = (knee - hip)
        mid = hip + thigh_ax * 0.55 + Vector((-sg * 0.025 * s, -0.025 * s, 0))
        add = hip + thigh_ax * 0.8 + Vector((-sg * 0.02 * s, 0.0, 0))
        pop = knee + Vector((0, 0.028 * s, 0.02 * s))
        pt = knee + (ank - knee) * 0.5 + Vector((-sg * 0.01 * s, 0.022 * s, 0))
        ma = ank + Vector((-sg * 0.022 * s, 0.012 * s, 0.01 * s))
        tube("iliac_artery_" + side, "artery", [bif, (bif + ing) * 0.5 + Vector((0, 0.01, 0)), ing], 0.005 * s)
        tube("femoral_artery_" + side, "artery", [ing, mid, add, pop, pt, ma], [0.0045 * s, 0.004 * s, 0.0038 * s, 0.0032 * s, 0.002 * s, 0.0015 * s])
        off = Vector((-sg * 0.01 * s, 0.004, 0))
        tube("iliac_vein_" + side, "vein", [ivc[-1], (ivc[-1] + ing) * 0.5 + off, ing + off], 0.0065 * s)
        tube("femoral_vein_" + side, "vein", [ing + off, mid + off, add + off, pop + Vector((0, 0.006, 0))], [0.006 * s, 0.0055 * s, 0.005 * s, 0.0045 * s])
        # neck + arm
        Fn2, Bn2, Wn2 = Fn, Bn, Wn
        cb = Vector((sg * 0.012, arch.y, arch.z))
        car_top = P["head"] + Vector((sg * 0.03 * s, -0.012 * s, 0.01 * s))
        tube("carotid_" + side, "artery", [cb, Vector((sg * 0.022 * s, Fn2 + 0.028 * s, zneck)), car_top], 0.0035 * s)
        tube("jugular_" + side, "vein", [Vector((sg * 0.02 * s, arch.y + 0.005, zssn)), Vector((sg * 0.032 * s, Fn2 + 0.034 * s, zneck)), car_top + Vector((sg * 0.008, 0.005, 0))], 0.006 * s)
        U, Lw, Hd = P["upperarm_" + side], P["lowerarm_" + side], P["hand_" + side]
        axl = U + Vector((-sg * 0.01 * s, -0.008 * s, -0.025 * s))
        ua = Lw - U
        med = Vector((-sg, 0, 0))
        br = [cb, Vector((sg * 0.06 * s, arch.y - 0.01, zssn - 0.005)), axl, U + ua * 0.5 + med * 0.022 * s + Vector((0, -0.01 * s, 0)), Lw + Vector((0, -0.018 * s, 0)) + med * 0.006]
        tube("subclavian_brachial_" + side, "artery", br, [0.0045 * s, 0.0042 * s, 0.004 * s, 0.003 * s, 0.0025 * s])
        lat = (Lw - U).cross(Hd - Lw)
        lat = lat.normalized() if lat.length > 1e-6 else Vector((0, 1, 0))
        fw = (Hd - Lw).normalized(); side_v = fw.cross(lat).normalized()
        tube("radial_artery_" + side, "artery", [br[-1], Hd + side_v * 0.014 * s + Vector((0, -0.008, 0))], 0.0015 * s)
        tube("ulnar_artery_" + side, "artery", [br[-1], Hd - side_v * 0.014 * s + Vector((0, -0.008, 0))], 0.0015 * s)
        tube("brachial_vein_" + side, "vein", [axl + med * 0.006, br[3] + med * 0.006, br[4] + med * 0.006], 0.0035 * s)
    return S


def _ell_mesh(b, st, segs=24, rings=12):
    c, r, ax = st["c"], st["r"], st["axes"]
    M = Matrix((ax[0] * r[0], ax[1] * r[1], ax[2] * r[2])).transposed()
    vs = []
    top = b.verts.new(c + M @ Vector((0, 0, 1)))
    for i in range(1, rings):
        th = math.pi * i / rings
        ring = []
        for j in range(segs):
            ph = 2 * math.pi * j / segs
            ring.append(b.verts.new(c + M @ Vector((math.sin(th) * math.cos(ph), math.sin(th) * math.sin(ph), math.cos(th)))))
        vs.append(ring)
    bot = b.verts.new(c + M @ Vector((0, 0, -1)))
    fs = []
    for j in range(segs):
        fs.append(b.faces.new((top, vs[0][(j + 1) % segs], vs[0][j])))
        fs.append(b.faces.new((bot, vs[-1][j], vs[-1][(j + 1) % segs])))
    for i in range(len(vs) - 1):
        for j in range(segs):
            fs.append(b.faces.new((vs[i][j], vs[i][(j + 1) % segs], vs[i + 1][(j + 1) % segs], vs[i + 1][j])))
    return fs


def _tube_mesh(b, st, segs=10):
    pts, rs = st["pts"], st["r"]
    if len(pts) < 2:
        return []
    rings = []
    prev_n = None
    for i, p in enumerate(pts):
        t = (pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)]).normalized()
        if prev_n is None:
            prev_n = t.orthogonal().normalized()
        n = (prev_n - t * prev_n.dot(t)).normalized()
        bi = t.cross(n)
        prev_n = n
        rings.append([b.verts.new(p + (n * math.cos(2 * math.pi * j / segs) + bi * math.sin(2 * math.pi * j / segs)) * rs[i]) for j in range(segs)])
    fs = []
    for i in range(len(rings) - 1):
        for j in range(segs):
            fs.append(b.faces.new((rings[i][j], rings[i][(j + 1) % segs], rings[i + 1][(j + 1) % segs], rings[i + 1][j])))
    for ring, flip in ((rings[0], True), (rings[-1], False)):
        f = b.faces.new(ring if not flip else list(reversed(ring)))
        fs.append(f)
    return fs


def make_mesh(name, S, ALL, arm, fsec):
    """one skinned mesh, material slot per tissue; weights = inverse-distance blend of the 4 nearest skin vertices of the
    section the structure lives in (torso/head organs never pick up arm weights)."""
    me = ALL.data
    slots = [m.name for m in me.materials]
    gname = {g.index: g.name for g in ALL.vertex_groups}
    vsec = {}
    for p, s in zip(me.polygons, fsec):
        if slots[p.material_index] == "skin":
            for vi in p.vertices:
                vsec.setdefault(vi, s)
    trees = {}
    for key, secset in (("axial", {"torso", "head"}), ("all", None)):
        idx = [i for i, s in vsec.items() if secset is None or s in secset]
        kd = KDTree(len(idx))
        for k, i in enumerate(idx):
            kd.insert(me.vertices[i].co, i)
        kd.balance()
        trees[key] = kd
    tissues = sorted({st["tissue"] for st in S})
    b = bmesh.new()
    fmat = []
    vtree = []
    for st in S:
        fs = _ell_mesh(b, st) if st["kind"] == "ellipsoid" else _tube_mesh(b, st)
        limb = any(k in st["name"] for k in ("humerus", "radius", "ulna", "femur", "tibia", "fibula", "foot_bones", "femoral", "brachial", "radial", "ulnar", "popliteal"))
        for f in fs:
            f.material_index = tissues.index(st["tissue"])
            for v in f.verts:
                v.tag = limb
    b.verts.index_update()
    nm = bpy.data.meshes.new(name)
    b.to_mesh(nm)
    limbflags = [v.tag for v in b.verts]
    b.free()
    for t in tissues:
        mat = bpy.data.materials.get("anat_" + t) or bpy.data.materials.new("anat_" + t)
        nm.materials.append(mat)
    for p in nm.polygons:
        p.use_smooth = True
    ob = bpy.data.objects.new(name, nm)
    bpy.context.scene.collection.objects.link(ob)
    ob.parent = arm
    md = ob.modifiers.new("Armature", "ARMATURE"); md.object = arm
    uv = nm.uv_layers.new(name="UVMap"); nm.uv_layers.new(name="UVTex")
    groups = {}
    for v in nm.vertices:
        kd = trees["all" if limbflags[v.index] else "axial"]
        acc = {}
        for co, i, d in kd.find_n(v.co, 4):
            w = 1.0 / max(d, 1e-4)
            for ge in me.vertices[i].groups:
                acc[gname[ge.group]] = acc.get(gname[ge.group], 0) + ge.weight * w
        tot = sum(acc.values()) or 1.0
        for k, w in sorted(acc.items(), key=lambda x: -x[1])[:4]:
            g = groups.get(k) or ob.vertex_groups.new(name=k)
            groups[k] = g
            g.add([v.index], w / tot, "REPLACE")
    return ob, tissues


def primitives_json(S, FR, P, ALL, fsec):
    """structures in UE bone-local coordinates (cm): ellipsoids {center, axes (unit, bone-local), radii} and tubes split
    into capsules {a, b, radius}; each attached to the bone with the largest skin weight near it."""
    me = ALL.data
    gname = {g.index: g.name for g in ALL.vertex_groups}
    slots = [m.name for m in me.materials]
    idx = [i for p in me.polygons if slots[p.material_index] == "skin" for i in p.vertices]
    idx = sorted(set(idx))
    kd = KDTree(len(idx))
    for i in idx:
        kd.insert(me.vertices[i].co, i)
    kd.balance()
    # only bones with physics bodies are reported as attach bones (what a trace returns)
    body_bones = set(BP.BODIES.keys())
    parents = {}

    def attach(p, limb_hint=None):
        acc = {}
        for co, i, d in kd.find_n(p, 6):
            for ge in me.vertices[i].groups:
                acc[gname[ge.group]] = acc.get(gname[ge.group], 0) + ge.weight / max(d, 1e-3)
        # map every bone to its body bone (walk to the parent until a body bone)
        agg = {}
        for bn, w in acc.items():
            n = bn
            while n and n not in body_bones:
                n = BP.PARENTS.get(n)
            if n:
                agg[n] = agg.get(n, 0) + w
        return max(agg.items(), key=lambda x: x[1])[0] if agg else "pelvis"
    out = []
    for st in S:
        if st["kind"] == "ellipsoid":
            b = attach(st["c"])
            out.append({"name": st["name"], "tissue": st["tissue"], "bone": b, "type": "ellipsoid", "center": BP.ue_local_point(FR, b, st["c"]),
                        "axes": [BP.ue_local_dir(FR, b, a) for a in st["axes"]], "radii": [round(r * 100, 3) for r in st["r"]]})
        else:
            for i in range(len(st["pts"]) - 1):
                a, c = st["pts"][i], st["pts"][i + 1]
                b = attach((a + c) * 0.5)
                out.append({"name": "%s.%d" % (st["name"], i), "tissue": st["tissue"], "bone": b, "type": "capsule",
                            "a": BP.ue_local_point(FR, b, a), "b": BP.ue_local_point(FR, b, c),
                            "radius": round((st["r"][i] + st["r"][i + 1]) * 50, 3)})
    return out
