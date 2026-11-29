# HUMANASSET: post-processing of a built human (Blender): modular sections, sever caps, severed-limb meshes, bind-pose
# position maps and the physics-asset spec. Called by build_variant.py after the meshes are joined and skinned to the
# UE5-mannequin armature.
#
# Conventions: Blender space (m, faces -Y). UE component space: p_ue = S p_bl * 100 with S = diag(1,-1,1).
# UE bone-local coordinates of a Blender world point: S R_bl^T (p - t_bl) * 100 (R_bl, t_bl = the bone's Blender rest frame).
import math, json, os
import bpy, bmesh
import numpy as np
from mathutils import Matrix, Vector

S3 = Matrix(((1, 0, 0), (0, -1, 0), (0, 0, 1)))

# ------------------------------------------------------------------------------------------------ sections
SECTION_ROOTS = {"head": "neck_02", "upperarm_l": "upperarm_l", "lowerarm_l": "lowerarm_l", "hand_l": "hand_l",
                 "upperarm_r": "upperarm_r", "lowerarm_r": "lowerarm_r", "hand_r": "hand_r",
                 "thigh_l": "thigh_l", "calf_l": "calf_l", "foot_l": "foot_l",
                 "thigh_r": "thigh_r", "calf_r": "calf_r", "foot_r": "foot_r"}
SECTIONS = ["torso"] + list(SECTION_ROOTS.keys())
# sever points: joint name -> (proximal section, distal section)
SEVER = {"neck": ("torso", "head"),
         "shoulder_l": ("torso", "upperarm_l"), "elbow_l": ("upperarm_l", "lowerarm_l"), "wrist_l": ("lowerarm_l", "hand_l"),
         "shoulder_r": ("torso", "upperarm_r"), "elbow_r": ("upperarm_r", "lowerarm_r"), "wrist_r": ("lowerarm_r", "hand_r"),
         "hip_l": ("torso", "thigh_l"), "knee_l": ("thigh_l", "calf_l"), "ankle_l": ("calf_l", "foot_l"),
         "hip_r": ("torso", "thigh_r"), "knee_r": ("thigh_r", "calf_r"), "ankle_r": ("calf_r", "foot_r")}
HEAD_SLOTS = {"eyes", "eyebrows", "eyelashes", "teeth", "tongue", "hair"}


def bone_section_map(parents):
    out = {}
    for b in parents:
        n = b
        sec = "torso"
        while n:
            hit = [s for s, r in SECTION_ROOTS.items() if r == n]
            if hit:
                sec = hit[0]
                break
            n = parents.get(n)
        out[b] = sec
    return out


def subtree(parents, root):
    kids = {}
    for b, p in parents.items():
        kids.setdefault(p, []).append(b)
    out, st = set(), [root]
    while st:
        n = st.pop()
        out.add(n)
        st.extend(kids.get(n, []))
    return out


def ue_local_point(FR, bone, p):
    R = FR[bone].to_3x3(); t = FR[bone].translation
    v = S3 @ (R.transposed() @ (p - t)) * 100.0
    return [round(v.x, 3), round(v.y, 3), round(v.z, 3)]


def ue_local_dir(FR, bone, d):
    R = FR[bone].to_3x3()
    v = S3 @ (R.transposed() @ d)
    v.normalize()
    return [round(v.x, 5), round(v.y, 5), round(v.z, 5)]


def to_ue_cs(p):
    return (p.x * 100.0, -p.y * 100.0, p.z * 100.0)


# ------------------------------------------------------------------------------------------------ position maps
def bake_position_map(obj, slot_filter, path, res=1024, dilate=12):
    """UV0 -> reference-pose component-space position (UE cm), float RGBA EXR; A = 1 covered, 0.5 dilated, 0 empty."""
    me = obj.data
    me.calc_loop_triangles()
    uv = me.uv_layers["UVMap"].data
    slots = [m.name for m in me.materials]
    img = np.zeros((res, res, 4), dtype=np.float32)
    co = np.array([to_ue_cs(v.co) for v in me.vertices], dtype=np.float64)
    ntri = 0
    for tri in me.loop_triangles:
        if not slot_filter(slots[tri.material_index]):
            continue
        ntri += 1
        uvs = np.array([uv[l].uv[:] for l in tri.loops]) * res
        P = co[list(tri.vertices)]
        x0, y0 = np.floor(uvs.min(0)).astype(int)
        x1, y1 = np.ceil(uvs.max(0)).astype(int)
        x0, y0 = max(x0, 0), max(y0, 0)
        x1, y1 = min(x1, res - 1), min(y1, res - 1)
        if x1 < x0 or y1 < y0:
            continue
        xs, ys = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        (ax, ay), (bx, by), (cx, cy) = uvs
        den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
        if abs(den) < 1e-12:
            continue
        l1 = ((by - cy) * (xs - cx) + (cx - bx) * (ys - cy)) / den
        l2 = ((cy - ay) * (xs - cx) + (ax - cx) * (ys - cy)) / den
        l3 = 1 - l1 - l2
        m = (l1 >= -1e-4) & (l2 >= -1e-4) & (l3 >= -1e-4)
        if not m.any():
            continue
        pos = l1[..., None] * P[0] + l2[..., None] * P[1] + l3[..., None] * P[2]
        sub = img[y0:y1 + 1, x0:x1 + 1]
        sub[m, :3] = pos[m]
        sub[m, 3] = 1.0
    # dilation: copy covered neighbours outward (keeps bilinear lookups at island borders valid)
    for _ in range(dilate):
        a = img[..., 3]
        empty = a == 0
        if not empty.any():
            break
        acc = np.zeros_like(img[..., :3]); cnt = np.zeros(a.shape, np.float32)
        for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1), (-1, -1), (-1, 1), (1, -1), (1, 1)):
            sh = np.roll(np.roll(img, dy, 0), dx, 1)
            ok = sh[..., 3] > 0
            acc[ok] += sh[..., :3][ok]; cnt[ok] += 1
        fill = empty & (cnt > 0)
        img[fill, :3] = acc[fill] / cnt[fill][:, None]
        img[fill, 3] = 0.5
    covered = img[..., 3] == 1.0
    bmin = img[covered, :3].min(0).tolist() if covered.any() else [0, 0, 0]
    bmax = img[covered, :3].max(0).tolist() if covered.any() else [0, 0, 0]
    bi = bpy.data.images.new(os.path.basename(path), res, res, alpha=True, float_buffer=True)
    bi.colorspace_settings.name = "Non-Color"
    bi.pixels.foreach_set(img.reshape(-1))  # Blender image rows start at the bottom = UV v=0, same as our raster (y = v*res)
    # half-float ZIP EXR through the scene's render settings (Raw view = no colour transform; verified round trip within
    # half precision: <= 0.02 cm at 120 cm). UE imports EXR as RGBA16F (TC_HDR) anyway.
    sc = bpy.context.scene; st = sc.render.image_settings
    st.file_format = "OPEN_EXR"; st.color_depth = "16"; st.exr_codec = "ZIP"; st.color_mode = "RGBA"
    try:
        st.color_management = "OVERRIDE"; st.view_settings.view_transform = "Raw"
    except Exception:
        pass
    bi.save_render(path, scene=sc)
    bpy.data.images.remove(bi)
    return {"file": os.path.basename(path), "res": res, "tris": ntri, "coverage": float(covered.mean()),
            "boundsMinCm": [round(x, 2) for x in bmin], "boundsMaxCm": [round(x, 2) for x in bmax],
            "encoding": "RGB = reference-pose component-space position in cm (UE axes, same space as USkeletalMesh ref pose), A = 1 covered / 0.5 dilated (12 px) / 0 empty; sample with the mesh UV0 in UE like any texture (Blender v-up / UE v-down flips cancel)"}


# ------------------------------------------------------------------------------------------------ split into sections
def assign_sections(obj, bone_sec):
    me = obj.data
    slots = [m.name for m in me.materials]
    gname = {g.index: g.name for g in obj.vertex_groups}
    vsec = []
    for v in me.vertices:
        sc = {}
        for ge in v.groups:
            s = bone_sec.get(gname[ge.group], "torso")
            sc[s] = sc.get(s, 0) + ge.weight
        vsec.append(sc)
    fsec = []
    for p in me.polygons:
        if slots[p.material_index] in HEAD_SLOTS:
            fsec.append("head"); continue
        sc = {}
        for vi in p.vertices:
            for s, w in vsec[vi].items():
                sc[s] = sc.get(s, 0) + w
        fsec.append(max(sc.items(), key=lambda x: x[1])[0] if sc else "torso")
    # island cleanup: small connected pieces of a section inside another section are merged into their neighbour
    bm_ = bmesh.new(); bm_.from_mesh(me); bm_.faces.ensure_lookup_table()
    for _ in range(3):
        seen = [False] * len(fsec)
        changed = 0
        for f0 in bm_.faces:
            if seen[f0.index]:
                continue
            s0 = fsec[f0.index]; comp = [f0.index]; seen[f0.index] = True; st = [f0]; nb = {}
            while st:
                f = st.pop()
                for e in f.edges:
                    for g in e.link_faces:
                        if g.index == f.index:
                            continue
                        if fsec[g.index] == s0 and slots[g.material_index] == slots[f.material_index]:
                            if not seen[g.index]:
                                seen[g.index] = True; comp.append(g.index); st.append(g)
                        elif fsec[g.index] != s0:
                            nb[fsec[g.index]] = nb.get(fsec[g.index], 0) + 1
            if len(comp) < 25 and nb and slots[f0.material_index] not in HEAD_SLOTS:
                tgt = max(nb.items(), key=lambda x: x[1])[0]
                for i in comp:
                    fsec[i] = tgt
                changed += 1
        if not changed:
            break
    bm_.free()
    return fsec


def ordered_loops(edges):
    adj = {}
    for a, b in edges:
        adj.setdefault(a, []).append(b); adj.setdefault(b, []).append(a)
    loops, used = [], set()
    for start in list(adj.keys()):
        if start in used:
            continue
        loop = [start]; used.add(start); prev = None; cur = start
        while True:
            nxt = [n for n in adj[cur] if n != prev and n not in used]
            if not nxt:
                break
            prev, cur = cur, nxt[0]
            loop.append(cur); used.add(cur)
        loops.append(loop)
    return loops


def sever_loops(obj, fsec):
    me = obj.data
    slots = [m.name for m in me.materials]
    bm_ = bmesh.new(); bm_.from_mesh(me)
    pairs = {}
    for e in bm_.edges:
        lf = [f for f in e.link_faces if slots[f.material_index] == "skin"]
        if len(lf) != 2:
            continue
        a, b = fsec[lf[0].index], fsec[lf[1].index]
        if a != b:
            pairs.setdefault(frozenset((a, b)), []).append((e.verts[0].index, e.verts[1].index))
    bm_.free()
    out = {}
    for j, (p, c) in SEVER.items():
        es = pairs.get(frozenset((p, c)), [])
        loops = ordered_loops(es)
        out[j] = max(loops, key=len) if loops else []
    return out, {"/".join(sorted(k)): len(v) for k, v in pairs.items()}


def copy_object_faces(src, name, face_mask, keep_slots=None):
    me = src.data
    b = bmesh.new(); b.from_mesh(me)
    b.faces.ensure_lookup_table()
    kill = [f for f in b.faces if not face_mask[f.index]]
    bmesh.ops.delete(b, geom=kill, context="FACES_ONLY")
    loose = [v for v in b.verts if not v.link_faces]
    bmesh.ops.delete(b, geom=loose, context="VERTS")
    nm = bpy.data.meshes.new(name)
    b.to_mesh(nm); b.free()
    for m in me.materials:
        nm.materials.append(m)
    ob = bpy.data.objects.new(name, nm)
    bpy.context.scene.collection.objects.link(ob)
    for g in src.vertex_groups:
        ob.vertex_groups.new(name=g.name)
    ob.parent = src.parent
    md = ob.modifiers.new("Armature", "ARMATURE"); md.object = src.parent
    remove_unused_materials(ob)
    return ob


def remove_unused_materials(ob):
    # NOTE: Mesh.materials.clear() resets every polygon's material_index to 0 -> remap AFTER rebuilding the slot list
    me = ob.data
    old_idx = [p.material_index for p in me.polygons]
    used = sorted(set(old_idx))
    remap = {old: i for i, old in enumerate(used)}
    mats = [me.materials[i] for i in used]
    me.materials.clear()
    for m in mats:
        me.materials.append(m)
    for p, oi in zip(me.polygons, old_idx):
        p.material_index = remap[oi]


def set_custom_normals_from(ob, orig_attr, vnormals):
    me = ob.data
    oi = me.attributes[orig_attr].data
    ns = [vnormals[oi[i].value] for i in range(len(me.vertices))]
    me.normals_split_custom_set_from_vertices(ns)


def fold_weights(ob, keep_bones, root):
    """every weight on a bone outside keep_bones moves to root (severed limb: rigid on its own chain)."""
    gname = {g.index: g.name for g in ob.vertex_groups}
    rg = ob.vertex_groups.get(root) or ob.vertex_groups.new(name=root)
    for v in ob.data.vertices:
        moved = 0.0
        for ge in list(v.groups):
            n = gname[ge.group]
            if n not in keep_bones and ge.weight > 0:
                moved += ge.weight
                ob.vertex_groups[n].remove([v.index])
        if moved > 0:
            cur = 0.0
            for ge in v.groups:
                if ge.group == rg.index:
                    cur = ge.weight
            rg.add([v.index], cur + moved, "REPLACE")


# ------------------------------------------------------------------------------------------------ caps
def build_cap(name, src_obj, loop, n_dir, weights_fixed=None, outward=True, mat_name="cap"):
    """Fills a cut loop: rings toward the centroid + center fan. Planar UV0 in the cut plane (also copied to UVTex).
    weights_fixed: {bone: 1.0} for a rigid cap; else the loop vertices' own weights (blended toward the average inside)."""
    me = src_obj.data
    P = [me.vertices[i].co.copy() for i in loop]
    c0 = sum(P, Vector()) / len(P)
    # Newell normal, oriented along n_dir
    n = Vector()
    for i in range(len(P)):
        a, b = P[i], P[(i + 1) % len(P)]
        n += Vector(((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y)))
    n.normalize()
    if n.dot(n_dir) < 0:
        n = -n
    fwd = Vector((0, -1, 0))
    e1 = fwd - n * fwd.dot(n)
    if e1.length < 1e-4:
        e1 = Vector((0, 0, 1)) - n * n.z
    e1.normalize(); e2 = n.cross(e1)
    R = max((p - c0).length for p in P) * 1.08
    rings = [1.0, 0.62, 0.3]
    verts = []
    for r in rings:
        for p in P:
            verts.append(c0 + (p - c0) * r)
    verts.append(c0)
    N = len(P)
    faces = []
    for k in range(len(rings) - 1):
        for i in range(N):
            a, b = k * N + i, k * N + (i + 1) % N
            c, d = (k + 1) * N + (i + 1) % N, (k + 1) * N + i
            faces.append([a, b, c, d])
    ci = len(verts) - 1
    last = (len(rings) - 1) * N
    for i in range(N):
        faces.append([last + i, last + (i + 1) % N, ci])
    nm = bpy.data.meshes.new(name)
    nm.from_pydata([tuple(v) for v in verts], [], faces)
    nm.update()
    # orientation: outward = +n
    want = n if outward else -n
    avg = Vector()
    for p in nm.polygons:
        avg += p.normal
    if avg.dot(want) < 0:
        for p in nm.polygons:
            p.flip()
        nm.update()
    uvl = nm.uv_layers.new(name="UVMap")
    for p in nm.polygons:
        for li in p.loop_indices:
            v = nm.vertices[nm.loops[li].vertex_index].co
            d = v - c0
            uvl.data[li].uv = (0.5 + d.dot(e1) / (2 * R), 0.5 + d.dot(e2) / (2 * R))
    t = nm.uv_layers.new(name="UVTex")
    for i, l in enumerate(uvl.data):
        t.data[i].uv = l.uv
    mat = bpy.data.materials.get(mat_name) or bpy.data.materials.new(mat_name)
    nm.materials.append(mat)
    for p in nm.polygons:
        p.use_smooth = False
    ob = bpy.data.objects.new(name, nm)
    bpy.context.scene.collection.objects.link(ob)
    ob.parent = src_obj.parent
    md = ob.modifiers.new("Armature", "ARMATURE"); md.object = src_obj.parent
    gname = {g.index: g.name for g in src_obj.vertex_groups}
    if weights_fixed:
        for bn, w in weights_fixed.items():
            ob.vertex_groups.new(name=bn).add(list(range(len(verts))), w, "REPLACE")
    else:
        lw = []
        for i in loop:
            d = {}
            for ge in me.vertices[i].groups:
                if ge.weight > 0:
                    d[gname[ge.group]] = ge.weight
            lw.append(d)
        avgw = {}
        for d in lw:
            for k, w in d.items():
                avgw[k] = avgw.get(k, 0) + w / len(lw)
        groups = {}

        def put(vi, d):
            s = sum(d.values()) or 1.0
            for k, w in sorted(d.items(), key=lambda x: -x[1])[:6]:
                g = groups.get(k) or ob.vertex_groups.new(name=k)
                groups[k] = g
                g.add([vi], w / s, "REPLACE")
        for k, r in enumerate(rings):
            blend = 1.0 - r  # 0 on the rim -> toward the average inside
            for i in range(N):
                d = {}
                for kk, w in lw[i].items():
                    d[kk] = d.get(kk, 0) + w * (1 - blend)
                for kk, w in avgw.items():
                    d[kk] = d.get(kk, 0) + w * blend
                put(k * N + i, d)
        put(ci, avgw)
    poly2d = [[round((p - c0).dot(e1) * 100, 2), round((p - c0).dot(e2) * 100, 2)] for p in P]
    return ob, {"centroid": c0.copy(), "normal": n.copy(), "e1": e1.copy(), "e2": e2.copy(), "radius_cm": R * 100, "poly_cm": poly2d}


# ------------------------------------------------------------------------------------------------ physics spec
# de Leva P. (1996) Adjustments to Zatsiorsky-Seluyanov's segment inertia parameters. J Biomech 29(9):1223-1230, Table 4:
# relative segment masses (% of body mass). Trunk split: UPT (cervicale-xiphion), MPT (xiphion-omphalion), LPT (omphalion-hip joints).
DE_LEVA = {"male": {"head": 6.94, "UPT": 15.96, "MPT": 16.33, "LPT": 11.17, "upperarm": 2.71, "forearm": 1.62, "hand": 0.61,
                    "thigh": 14.16, "shank": 4.33, "foot": 1.37},
           "female": {"head": 6.68, "UPT": 15.45, "MPT": 14.65, "LPT": 12.47, "upperarm": 2.55, "forearm": 1.38, "hand": 0.56,
                      "thigh": 14.78, "shank": 4.81, "foot": 1.29}}

BODIES = {  # body bone -> (bone groups whose dominant vertices it fits, shape, de Leva segment)
    "pelvis": (["pelvis"], "hcapsule", "LPT"), "spine_01": (["spine_01"], "hcapsule", "LPT"),
    "spine_02": (["spine_02"], "hcapsule", "MPT"), "spine_03": (["spine_03"], "hcapsule", "MPT"),
    "spine_04": (["spine_04"], "hcapsule", "UPT"), "spine_05": (["spine_05"], "hcapsule", "UPT"),
    "clavicle_l": (["clavicle_l"], "capsule", "UPT"), "clavicle_r": (["clavicle_r"], "capsule", "UPT"),
    "neck_01": (["neck_01", "neck_02"], "capsule", "head"), "head": (["head"], "convex", "head")}
for _s in ("l", "r"):
    BODIES.update({
        "upperarm_" + _s: (["upperarm_" + _s, "upperarm_twist_01_" + _s, "upperarm_twist_02_" + _s], "capsule", "upperarm"),
        "lowerarm_" + _s: (["lowerarm_" + _s, "lowerarm_twist_01_" + _s, "lowerarm_twist_02_" + _s], "capsule", "forearm"),
        "hand_" + _s: (["hand_" + _s] + ["%s_%s_%s" % (f, k, _s) for f in ("index", "middle", "ring", "pinky") for k in ("metacarpal", "01", "02", "03")]
                       + ["thumb_0%d_%s" % (k, _s) for k in (1, 2, 3)], "convex", "hand"),
        "thigh_" + _s: (["thigh_" + _s, "thigh_twist_01_" + _s], "capsule", "thigh"),
        "thigh_twist_02_" + _s: (["thigh_twist_02_" + _s], "capsule", "thigh"),
        "calf_" + _s: (["calf_" + _s, "calf_twist_01_" + _s, "calf_twist_02_" + _s], "capsule", "shank"),
        "foot_" + _s: (["foot_" + _s, "ball_" + _s], "convex", "foot")})
# capsule axis end: body bone -> landmark bone the capsule points to
AXIS_TO = {"neck_01": "head", "clavicle_l": "upperarm_l", "clavicle_r": "upperarm_r"}
for _s in ("l", "r"):
    AXIS_TO.update({"upperarm_" + _s: "lowerarm_" + _s, "lowerarm_" + _s: "hand_" + _s, "thigh_" + _s: "thigh_twist_02_" + _s,
                    "thigh_twist_02_" + _s: "calf_" + _s, "calf_" + _s: "foot_" + _s})

NEXT_UP = {"spine_01": "spine_02", "spine_02": "spine_03", "spine_03": "spine_04", "spine_04": "spine_05", "spine_05": "neck_01", "neck_01": "head"}
# joints: child body -> (parent body, swing1 lo, swing1 hi, swing2 +-, twist +-, hinge kind). Anatomical ranges of motion
# (deg): AAOS (1965) Joint Motion; Soucie et al. (2011) Haemophilia 17:500-507 (healthy adult ROM: shoulder, elbow, wrist,
# hip, knee, ankle); spine per motion segment from White & Panjabi (1990) Clinical Biomechanics of the Spine, 2nd ed.
# (lumbar flex/ext 12-17 deg, lateral 6, axial 2 per level; thoracic flex/ext 4-6, lateral 6, axial 2-8; C0-C2 flex/ext ~25,
# C1-C2 axial ~40 per side). Our lumbar joints span ~1.7 levels each, thoracic joints ~6 levels each.
# swing1 = flexion(+)/extension(-) about the hinge; ranges are measured from the reference (A-) pose.
JOINTS = {
    "spine_01": ("pelvis", -8, 17, 5, 3, "up"), "spine_02": ("spine_01", -8, 17, 5, 3, "up"), "spine_03": ("spine_02", -8, 17, 5, 3, "up"),
    "spine_04": ("spine_03", -10, 20, 18, 15, "up"), "spine_05": ("spine_04", -10, 20, 18, 15, "up"),
    "neck_01": ("spine_05", -50, 40, 35, 40, "up"), "head": ("neck_01", -15, 15, 8, 40, "up")}
for _s in ("l", "r"):
    JOINTS.update({
        "clavicle_" + _s: ("spine_05", -10, 40, 20, 20, "clavicle"),  # SC joint: elevation ~40 / depression ~10, pro/retraction ~20 (AAOS 1965)
        "upperarm_" + _s: ("clavicle_" + _s, -45, 110, 70, 50, "down"), "lowerarm_" + _s: ("upperarm_" + _s, None, 145, 3, 40, "elbow"),
        "hand_" + _s: ("lowerarm_" + _s, -65, 70, 25, 10, "wrist"),
        "thigh_" + _s: ("pelvis", -20, 120, 35, 35, "down"), "thigh_twist_02_" + _s: ("thigh_" + _s, -1, 1, 1, 2, "down"),
        "calf_" + _s: ("thigh_" + _s, -3, 140, 3, 10, "knee"), "foot_" + _s: ("calf_" + _s, -50, 20, 25, 10, "ankle")})


SPINE_SLABS = ["pelvis", "spine_01", "spine_02", "spine_03", "spine_04", "spine_05", "neck_01"]


def physics_spec(obj_list, FR, P, sex, total_mass, offset_sign=1.0, fsec=None):
    """obj_list: skinned meshes to fit (skin + clothes). P: joint positions (Blender). fsec: face sections of obj_list[0].
    Horizontal spine capsules are fitted to height slabs (bone joint -> next joint) of the trunk; limb capsules span their
    bone segment with the radius of the flesh around it."""
    pts = {b: [] for b in BODIES}
    slab_pts = []  # (co, section) of trunk skin + clothing vertices
    if fsec is not None:
        ob0 = obj_list[0]
        sl0 = [m.name for m in ob0.data.materials]
        vs = {}
        for p, sname in zip(ob0.data.polygons, fsec):
            nm = sl0[p.material_index]
            if nm == "skin" or nm.startswith("cloth"):
                for vi in p.vertices:
                    vs.setdefault(vi, sname)
        slab_pts = [(ob0.data.vertices[i].co.copy(), sname) for i, sname in vs.items() if sname in ("torso", "thigh_l", "thigh_r")]
    g2b = {}
    for b, (gs, _, _) in BODIES.items():
        for g in gs:
            g2b[g] = b
    for ob in obj_list:
        gname = {g.index: g.name for g in ob.vertex_groups}
        slots = [m.name for m in ob.data.materials]
        vok = set()
        for p in ob.data.polygons:
            if slots[p.material_index] == "skin" or slots[p.material_index].startswith("cloth"):
                vok.update(p.vertices)
        for v in ob.data.vertices:
            if v.index not in vok:
                continue
            sc = {}
            for ge in v.groups:
                b = g2b.get(gname[ge.group])
                if b:
                    sc[b] = sc.get(b, 0) + ge.weight
            if sc:
                b = max(sc.items(), key=lambda x: x[1])
                if b[1] > 0.3:
                    pts[b[0]].append(v.co.copy())
    lat_w = (P["thigh_l"] - P["thigh_r"]).normalized()
    fwd_w = Vector((0, -1, 0))
    bodies, vols, shapes_world = [], {}, {}
    for b, (gs, shape, seg) in BODIES.items():
        Q = pts[b]
        if len(Q) < 8:
            continue
        R = FR[b].to_3x3(); t = FR[b].translation
        loc = np.array([tuple(S3 @ (R.transposed() @ (q - t)) * 100.0) for q in Q])
        ent = {"bone": b, "segment": seg}
        if shape == "hcapsule" and slab_pts:
            # horizontal (TLOU2) capsule on the trunk slab from this joint to the next one: radius = half the front-back depth
            i = SPINE_SLABS.index(b)
            z0 = (min(P["thigh_l"].z, P["thigh_r"].z) - 0.07) if b == "pelvis" else P[b].z
            z1 = P[SPINE_SLABS[i + 1]].z
            secs = ("torso", "thigh_l", "thigh_r") if b == "pelvis" else ("torso",)
            Qs = [q for q, sname in slab_pts if z0 <= q.z <= z1 and sname in secs]
            if b == "pelvis":
                hw = abs(P["thigh_l"].x - P["thigh_r"].x) * 0.5 + 0.12
                Qs = [q for q in Qs if abs(q.x) < hw]
            if len(Qs) < 8:
                Qs = Q
            xs = np.array([q.x for q in Qs]); ys = np.array([q.y for q in Qs])
            xlo, xhi = np.percentile(xs, 2), np.percentile(xs, 98)
            ylo, yhi = np.percentile(ys, 3), np.percentile(ys, 97)
            r = 0.5 * (yhi - ylo) * 0.97 * 100.0
            length = max(1.0, (xhi - xlo) * 100.0 - 2 * r)
            cw = Vector(((xlo + xhi) * 0.5, (ylo + yhi) * 0.5, (z0 + z1) * 0.5))
            cen = np.array(ue_local_point(FR, b, cw))
            ax = np.array(ue_local_dir(FR, b, Vector((1, 0, 0))))
            ent["sphyls"] = [{"center": [round(float(x), 3) for x in cen], "axis": [round(float(x), 5) for x in ax], "radius": round(float(r), 3), "length": round(float(length), 3)}]
            ent["slabZcm"] = [round(z0 * 100, 1), round(z1 * 100, 1)]
            vols[b] = math.pi * r * r * length + 4.0 / 3.0 * math.pi * r ** 3
            shapes_world[b] = ("capsule", cen, ax, r, length)
            bodies.append(ent)
            continue
        if shape in ("capsule", "hcapsule"):
            if shape == "capsule":
                ax_w = (P[AXIS_TO[b]] - P[b]).normalized()
                seg_len = (P[AXIS_TO[b]] - P[b]).length * 100.0
            else:
                ax_w = lat_w
                seg_len = None
            ax = np.array(ue_local_dir(FR, b, ax_w))
            tt = loc @ ax
            radial = loc - np.outer(tt, ax)
            if seg_len:
                # limb: capsule spans the bone segment; radius from the flesh around its middle 70 %
                sgn = 1.0
                mid = (tt > 0.15 * seg_len) & (tt < 0.85 * seg_len)
                if mid.sum() < 8:
                    mid = np.ones_like(tt, dtype=bool)
                c = radial[mid].mean(0)
                r = float(np.percentile(np.linalg.norm(radial[mid] - c, axis=1), 80))
                length = max(1.0, seg_len - r)
                cen = ax * seg_len * 0.5 + c
            else:
                lo, hi = np.percentile(tt, 1.5), np.percentile(tt, 98.5)
                fw = np.array(ue_local_dir(FR, b, fwd_w)); fw = fw - ax * fw.dot(ax); fw /= np.linalg.norm(fw)
                up = np.cross(ax, fw)
                d = loc @ fw; h = loc @ up
                dlo, dhi = np.percentile(d, 3), np.percentile(d, 97)
                r = 0.5 * (dhi - dlo) * 0.96
                cen = ax * (lo + hi) * 0.5 + fw * (dlo + dhi) * 0.5 + up * float(np.median(h))
                length = max(1.0, (hi - lo) - 2 * r)
            ent["sphyls"] = [{"center": [round(x, 3) for x in cen], "axis": [round(x, 5) for x in ax], "radius": round(float(r), 3), "length": round(float(length), 3)}]
            vols[b] = math.pi * r * r * length + 4.0 / 3.0 * math.pi * r ** 3
            shapes_world[b] = ("capsule", cen, ax, r, length)
        else:
            hull = convex_hull_points([Vector(p) for p in loc], 40)
            ent["convex"] = [[[round(c, 3) for c in p] for p in hull]]
            vols[b] = hull_volume(hull)
            mn = np.min(np.array(hull), 0); mx = np.max(np.array(hull), 0)
            shapes_world[b] = ("box", (mn + mx) / 2, None, float(np.linalg.norm(mx - mn) / 2), 0)
        bodies.append(ent)
    # de Leva masses, split among the bodies of a segment by fitted volume (one side's limb = one segment)
    tab = DE_LEVA["female" if sex == "female" else "male"]
    seg_bodies = {}
    for e in bodies:
        key = e["segment"] + ("_" + e["bone"][-1] if e["segment"] in ("upperarm", "forearm", "hand", "thigh", "shank", "foot") else "")
        seg_bodies.setdefault(key, []).append(e)
    for key, es in seg_bodies.items():
        seg = key.split("_")[0]
        m = total_mass * tab[seg] / 100.0
        vt = sum(vols[e["bone"]] for e in es)
        for e in es:
            e["massKg"] = round(m * vols[e["bone"]] / vt, 3)
            e["deLevaPct"] = round(tab[seg] * vols[e["bone"]] / vt, 3)
    # constraints
    cons = []
    present = {e["bone"] for e in bodies}
    for child, (par, lo, hi, s2, tw, kind) in JOINTS.items():
        if child not in present or par not in present:
            continue
        J = P[child]
        if kind == "up":
            pri = ((P[NEXT_UP[child]] if child in NEXT_UP else P[child] + Vector((0, 0, 0.15))) - J).normalized()
            hinge = Vector((1, 0, 0))
        elif kind in ("down", "knee"):
            pri = (P[AXIS_TO[child]] - J).normalized()
            hinge = Vector((-1, 0, 0)) if kind == "down" else Vector((1, 0, 0))
        elif kind == "clavicle":
            pri = (P[AXIS_TO[child]] - J).normalized()
            hinge = pri.cross(Vector((0, 0, 1)))  # + = elevation of the lateral end
        elif kind == "elbow":
            s = child[-1]
            u = (P["lowerarm_" + s] - P["upperarm_" + s]).normalized()
            pri = (P["hand_" + s] - J).normalized()
            hinge = u.cross(pri)
            theta0 = math.degrees(u.angle(pri))
            if hinge.length < 1e-3:
                hinge = Vector((0, 0, 1)); theta0 = 0.0
            lo, hi = -theta0 - 3.0, hi - theta0
        elif kind == "wrist":
            s = child[-1]
            pri = (P["middle_01_" + s] - J).normalized()
            hinge = (P["index_01_" + s] - P["pinky_01_" + s]).normalized()
        elif kind == "ankle":
            s = child[-1]
            pri = (P["ball_" + s] - J).normalized()
            hinge = Vector((-1, 0, 0))
        Z = (hinge - pri * hinge.dot(pri)).normalized()
        Y = Z.cross(pri)
        s1 = 0.5 * (hi - lo); c = 0.5 * (hi + lo) * offset_sign
        Rz = Matrix.Rotation(math.radians(c), 3, Z)
        X2, Y2 = Rz @ pri, Rz @ Y
        cons.append({"child": child, "parent": par, "pos1": ue_local_point(FR, child, J), "pri1": ue_local_dir(FR, child, pri),
                     "sec1": ue_local_dir(FR, child, Y), "pos2": ue_local_point(FR, par, J), "pri2": ue_local_dir(FR, par, X2),
                     "sec2": ue_local_dir(FR, par, Y2), "swing1": round(s1, 2), "swing2": float(s2), "twist": float(tw),
                     "flexRangeDeg": [round(lo, 1), round(hi, 1)], "kind": kind})
    # extra no-collide pairs: bodies whose fitted shapes overlap (or nearly touch, 1.5 cm) in the reference pose
    # (segment-segment distance of the capsules; convex bodies as their bounding sphere), plus anatomical neighbours that
    # touch in ordinary poses (trunk slabs vs upper arms / clavicles / thighs).
    segs = {}
    for e in bodies:
        b = e["bone"]
        kind_, cen, ax, r, length = shapes_world[b]
        Rb = FR[b].to_3x3(); tb = FR[b].translation
        cw = Rb @ (S3 @ Vector(cen)) / 100.0 + tb
        if kind_ == "capsule":
            aw = (Rb @ (S3 @ Vector(ax))).normalized()
            h = length * 0.5 / 100.0
            segs[b] = (cw - aw * h, cw + aw * h, r / 100.0)
        else:
            segs[b] = (cw, cw, r * 0.8 / 100.0)

    def segdist(p1, q1, p2, q2):
        d1, d2, r_ = q1 - p1, q2 - p2, p1 - p2
        a, e_, f = d1.dot(d1), d2.dot(d2), d2.dot(r_)
        if a < 1e-12 and e_ < 1e-12:
            return (p1 - p2).length
        if a < 1e-12:
            s_, t = 0.0, max(0.0, min(1.0, f / e_))
        else:
            c = d1.dot(r_)
            if e_ < 1e-12:
                t, s_ = 0.0, max(0.0, min(1.0, -c / a))
            else:
                bb = d1.dot(d2); den = a * e_ - bb * bb
                s_ = max(0.0, min(1.0, (bb * f - c * e_) / den)) if den > 1e-12 else 0.0
                t = (bb * s_ + f) / e_
                if t < 0:
                    t, s_ = 0.0, max(0.0, min(1.0, -c / a))
                elif t > 1:
                    t, s_ = 1.0, max(0.0, min(1.0, (bb - c) / a))
        return ((p1 + d1 * s_) - (p2 + d2 * t)).length
    linked = {frozenset((c["child"], c["parent"])) for c in cons}
    nocol = set()
    names = list(segs)
    for i in range(len(names)):
        for j in range(i + 1, len(names)):
            a, b = names[i], names[j]
            if frozenset((a, b)) in linked:
                continue
            pa_, qa, ra = segs[a]; pb, qb, rb = segs[b]
            if segdist(pa_, qa, pb, qb) < ra + rb + 0.015:
                nocol.add(tuple(sorted((a, b))))
    trunk = ["pelvis", "spine_01", "spine_02", "spine_03", "spine_04", "spine_05"]
    for t_ in trunk:
        for s_ in ("l", "r"):
            for limb in ("upperarm_" + s_, "clavicle_" + s_) + (("thigh_" + s_,) if t_ in ("pelvis", "spine_01", "spine_02") else ()):
                if t_ in segs and limb in segs and frozenset((t_, limb)) not in linked:
                    nocol.add(tuple(sorted((t_, limb))))
    nocol = [list(p) for p in sorted(nocol)]
    spec = {"bodies": bodies, "constraints": cons, "noCollide": nocol, "massKg": round(total_mass, 2), "sex": sex,
            "source": "masses: de Leva 1996 J Biomech 29:1223 Table 4; ROM: AAOS 1965, Soucie 2011, White & Panjabi 1990; layout: TLOU2 horizontal spine capsules + split thigh (Mattson GDC 2024)"}
    return spec


def convex_hull_points(points, max_verts=40):
    b = bmesh.new()
    for p in points:
        b.verts.new(p)
    res = bmesh.ops.convex_hull(b, input=b.verts)
    for v in [v for v in b.verts if not v.link_faces]:
        b.verts.remove(v)
    # reduce: collapse shortest edges until small enough
    while len(b.verts) > max_verts:
        e = min(b.edges, key=lambda e: e.calc_length())
        bmesh.ops.pointmerge(b, verts=list(e.verts), merge_co=(e.verts[0].co + e.verts[1].co) / 2)
    pts = [tuple(v.co) for v in b.verts]
    b.free()
    # re-hull to make sure the result is convex
    b = bmesh.new()
    for p in pts:
        b.verts.new(p)
    bmesh.ops.convex_hull(b, input=b.verts)
    out = [tuple(v.co) for v in b.verts if v.link_faces]
    b.free()
    return out


def hull_volume(pts):
    b = bmesh.new()
    for p in pts:
        b.verts.new(p)
    bmesh.ops.convex_hull(b, input=b.verts)
    for v in [v for v in b.verts if not v.link_faces]:
        b.verts.remove(v)
    vol = b.calc_volume(signed=False)
    b.free()
    return vol


# ------------------------------------------------------------------------------------------------ layering (poke-through)
def resolve_layers(layers, gap_garment=0.006, gap_skin=0.006, reach=0.04, skin_guard=None):
    """layers: objects ordered inner -> outer (skin first). Every vertex of an inner layer that lies outside, or closer
    than gap, to the surface of any OUTER layer within reach (4 cm) is moved to gap under that surface. Nearest points on
    an outer garment's open border (hems, cuffs, collars) are ignored so nothing dents just past a hem.
    skin_guard (W9 NECK 2026-11-29): {"region": set of skin vertex indices, "max_move": m, "min_dot": d}. A move of a skin
    vertex in the region counts as a real poke-through fix only when the garment face is roughly parallel to the skin
    (face normal . vertex normal >= min_dot), the vertex does not move outward along its own normal and the move is at most
    max_move. Any other move still happens here (so weights, sections, caps and position maps stay exactly as built
    before), but the vertex's pre-move position is recorded in skin_guard["natural"] and build_variant.py puts it back on
    the exported TORSO section (natural_twin / store_natural_delta / apply_natural_delta). Without that, neck skin next to
    a stand-up or folded collar (jacket lapel, roll neck, polo collar) is dragged up to the 4 cm reach onto the collar's
    back face and becomes the spike shards around the neck that the old BR head hid and a MetaHuman face does not."""
    from mathutils.bvhtree import BVHTree
    moved = {}
    for oi in range(1, len(layers)):
        outer = layers[oi]
        me_o = outer.data
        verts = [v.co.copy() for v in me_o.vertices]
        polys = [tuple(p.vertices) for p in me_o.polygons]
        bvh = BVHTree.FromPolygons(verts, polys)
        edge_faces = {}
        for p in me_o.polygons:
            for ek in p.edge_keys:
                edge_faces[ek] = edge_faces.get(ek, 0) + 1
        border = set()
        for (a, b), n in edge_faces.items():
            if n == 1:
                border.add(a); border.add(b)
        bad_face = [any(v in border for v in p.vertices) for p in me_o.polygons]
        fnorm = [p.normal.copy() for p in me_o.polygons]
        for ii in range(oi):
            inner = layers[ii]
            gap = gap_skin if ii == 0 else gap_garment
            cnt = 0
            guard = skin_guard if (ii == 0 and skin_guard is not None) else None
            if guard is not None:
                inner.data.update()
                vnrm = [v.normal.copy() for v in inner.data.vertices]
                nat = guard.setdefault("natural", {})
            for v in inner.data.vertices:
                hit = bvh.find_nearest(v.co, reach)
                if hit[0] is None:
                    continue
                loc, nrm, fi, dist = hit
                if bad_face[fi]:
                    continue
                n = fnorm[fi]
                s = (v.co - loc).dot(n)
                if s > -gap:
                    new = loc - n * gap
                    if guard is not None and v.index in guard["region"]:
                        mv = new - v.co; vn = vnrm[v.index]
                        if (n.dot(vn) < guard.get("min_dot", 0.3) or mv.dot(vn) > 0.0005
                                or mv.length > guard.get("max_move", 0.01)):
                            nat.setdefault(v.index, v.co.copy())
                    v.co = new
                    cnt += 1
            inner.data.update()
            moved["%s<%s" % (inner.name.split(".")[-1], outer.name.split(".")[-1])] = cnt
    return moved


# ------------------------------------------------------------------------------------------------ W9 NECK: natural neck skin
# resolve_layers(skin_guard=...) records the neck skin it dragged onto a collar; the TORSO section is exported with that
# skin back on the body surface (brh_natd = natural - built position, a generic point attribute that survives the join and
# the section split), while every other output (weights, sections, head, caps, severed parts, position maps, physics)
# stays exactly as built from the dragged layout.
NATD = "brh_natd"


def natural_twin(obj, skin_guard):
    """a temporary copy of obj (same modifiers) with the guarded skin at its natural position, or None. For the h set the
    twin is subdivided like obj so the natural positions of the subdivided surface are exact."""
    nat = skin_guard.get("natural", {}) if skin_guard else {}
    if not nat:
        return None
    tw = obj.copy(); tw.data = obj.data.copy(); tw.name = obj.name + "_nat"
    bpy.context.scene.collection.objects.link(tw)
    for i, co in nat.items():
        tw.data.vertices[i].co = co
    tw.data.update()
    return tw


def store_natural_delta(obj, twin):
    """brh_natd on obj = twin position - obj position (same vertex count / order). Removes the twin. Returns (n, max m)."""
    me = obj.data
    a = me.attributes.get(NATD) or me.attributes.new(NATD, "FLOAT_VECTOR", "POINT")
    n = 0; mx = 0.0
    if twin is not None:
        tv = twin.data.vertices
        assert len(tv) == len(me.vertices), "natural twin topology differs"
        for i, v in enumerate(me.vertices):
            dl = tv[i].co - v.co
            if dl.length > 1e-6:
                a.data[i].vector = dl; n += 1; mx = max(mx, dl.length)
            else:
                a.data[i].vector = (0.0, 0.0, 0.0)
        md = twin.data
        bpy.data.objects.remove(twin)
        bpy.data.meshes.remove(md)
    else:
        for i in range(len(me.vertices)):
            a.data[i].vector = (0.0, 0.0, 0.0)
    return n, mx


def apply_natural_delta(sec, ALL, fsec, sname="torso", other="head"):
    """move the vertices of section object `sec` by brh_natd and rebuild its custom normals from the natural geometry of
    ALL. Returns (moved verts, of them on the `other` section's boundary, max cm)."""
    me = sec.data
    if NATD not in me.attributes or "brh_orig" not in me.attributes:
        return 0, 0, 0.0
    nd = me.attributes[NATD].data; oi = me.attributes["brh_orig"].data
    sv = {}
    for p in ALL.data.polygons:
        for vi in p.vertices:
            sv.setdefault(vi, set()).add(fsec[p.index])
    shared = {vi for vi, ss in sv.items() if sname in ss and other in ss}
    moved = sh = 0; mx = 0.0
    for i, v in enumerate(me.vertices):
        dl = nd[i].vector
        if dl.length < 1e-7:
            continue
        v.co = v.co + dl; moved += 1; mx = max(mx, dl.length)
        sh += oi[i].value in shared
    me.update()
    if moved:
        tmp = ALL.data.copy()
        an = ALL.data.attributes[NATD].data
        for i, v in enumerate(tmp.vertices):
            v.co = v.co + an[i].vector
        tmp.update()
        VNn = [v.normal.copy() for v in tmp.vertices]
        bpy.data.meshes.remove(tmp)
        set_custom_normals_from(sec, "brh_orig", VNn)
    return moved, sh, mx * 100.0


def drop_attr(objs, name=NATD):
    for o in objs:
        if o is not None and o.type == "MESH" and name in o.data.attributes:
            o.data.attributes.remove(o.data.attributes[name])
