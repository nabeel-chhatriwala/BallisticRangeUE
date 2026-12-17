# W14 KIT: headless Blender generator of the closed, solid facade / precast / roof modules.
#   blender -b --factory-startup --python kitgen.py -- <spec.json> <out_dir> [only_prefix]
# spec.json: {"modules": {key: {"size": [w, t, h], ...piece extras}}}. For every module: one GLB <out>/<name>.glb, plus
# <out>/modules_out.json {key: {name, file, size, slots, children, tris, closed}}.
# Module frame (metres, = the layout piece frame): x along the facade, y into the building (outer face at y = 0 unless the
# module projects: cornices / sills / surrounds go to y < 0), z up; pivot = (0, 0, 0) front-bottom-left.
# Every module is ONE closed 2-manifold solid (EXACT booleans), world-scale UVs (1 UV unit = 1 m), material slots named
# for the kit materials (Render, Inner, Stone, Frame, Metal, Rustic, Precast, Panel, RoofTile, Slate, Copper, Concrete,
# Brick), vertex colour G = rising-damp mask on ground-storey modules. Glass panes / shutters / doors / balconies are
# CHILDREN (separate actors placed by kit.py, listed with their module-local box).
import bpy, bmesh, json, math, os, re, sys, time
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1:]
SPEC, OUT = argv[0], argv[1]
ONLY = argv[2] if len(argv) > 2 else ""
SWAP = os.environ.get("KIT_SWAPXY", "1") == "1"
os.makedirs(OUT, exist_ok=True)
SPECD = json.load(open(SPEC))
EPS = 0.0005


# ------------------------------------------------------------------------------------------------ scene helpers
def reset():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o, do_unlink=True)
    for me in list(bpy.data.meshes):
        bpy.data.meshes.remove(me)
    for c in list(bpy.data.collections):
        bpy.data.collections.remove(c)


_mats = {}


def mat(name):
    m = bpy.data.materials.get(name)
    if m is None:
        m = bpy.data.materials.new(name)
    return m


def new_obj(name, bm, matname):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me); bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    if isinstance(matname, (list, tuple)):
        for n in matname:
            ob.data.materials.append(mat(n))
    else:
        ob.data.materials.append(mat(matname))
    return ob


def box(name, x0, x1, y0, y1, z0, z1, m, inner_mat=None):
    """axis-aligned closed box; inner_mat -> the +y face gets material slot 1"""
    bm = bmesh.new()
    vs = [bm.verts.new((x, y, z)) for z in (z0, z1) for y in (y0, y1) for x in (x0, x1)]
    def V(i, j, k):
        return vs[k * 4 + j * 2 + i]
    faces = [
        (V(0, 0, 0), V(0, 1, 0), V(1, 1, 0), V(1, 0, 0)),   # bottom (-z)
        (V(0, 0, 1), V(1, 0, 1), V(1, 1, 1), V(0, 1, 1)),   # top (+z)
        (V(0, 0, 0), V(1, 0, 0), V(1, 0, 1), V(0, 0, 1)),   # front (-y)
        (V(0, 1, 0), V(0, 1, 1), V(1, 1, 1), V(1, 1, 0)),   # back (+y)
        (V(0, 0, 0), V(0, 0, 1), V(0, 1, 1), V(0, 1, 0)),   # left (-x)
        (V(1, 0, 0), V(1, 1, 0), V(1, 1, 1), V(1, 0, 1)),   # right (+x)
    ]
    for i, f in enumerate(faces):
        fa = bm.faces.new(f)
        fa.material_index = 1 if (inner_mat and i == 3) else 0
    bm.normal_update()
    return new_obj(name, bm, [m, inner_mat] if inner_mat else m)


def prism_xz(name, poly, y0, y1, m):
    """polygon [(x, z)] (counter-clockwise seen from -y) extruded along y from y0 to y1"""
    bm = bmesh.new()
    a = [bm.verts.new((x, y0, z)) for (x, z) in poly]
    b = [bm.verts.new((x, y1, z)) for (x, z) in poly]
    n = len(poly)
    bm.faces.new(a)
    bm.faces.new(list(reversed(b)))
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((a[i], b[i], b[j], a[j]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return new_obj(name, bm, m)


def prism_yz(name, poly, x0, x1, m):
    """profile [(y, z)] extruded along x from x0 to x1 (cornices, copings, slopes)"""
    bm = bmesh.new()
    a = [bm.verts.new((x0, y, z)) for (y, z) in poly]
    b = [bm.verts.new((x1, y, z)) for (y, z) in poly]
    n = len(poly)
    bm.faces.new(a)
    bm.faces.new(list(reversed(b)))
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((a[i], b[i], b[j], a[j]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return new_obj(name, bm, m)


def prism_xy(name, poly, z0, z1, m):
    """plan polygon [(x, y)] extruded along z"""
    bm = bmesh.new()
    a = [bm.verts.new((x, y, z0)) for (x, y) in poly]
    b = [bm.verts.new((x, y, z1)) for (x, y) in poly]
    n = len(poly)
    bm.faces.new(a)
    bm.faces.new(list(reversed(b)))
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((a[i], b[i], b[j], a[j]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return new_obj(name, bm, m)


def hull_obj(name, pts, m):
    bm = bmesh.new()
    for p in pts:
        bm.verts.new(p)
    bmesh.ops.convex_hull(bm, input=bm.verts)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return new_obj(name, bm, m)


def arch_poly(x0, x1, z0, zs, seg=14, z_round=None):
    """opening outline: rectangle from z0 up to the spring line zs, then a semicircular (or segmental) head"""
    cx, r = (x0 + x1) / 2.0, (x1 - x0) / 2.0
    pts = [(x0, z0), (x1, z0), (x1, zs)]
    rise = r if z_round is None else z_round
    for i in range(1, seg):
        a = math.pi * i / seg
        pts.append((cx + r * math.cos(a), zs + rise * math.sin(a)))
    pts.append((x0, zs))
    return pts


def apply_bool(target, operands, op):
    if not operands:
        return target
    coll = bpy.data.collections.new("ops_%s" % target.name)
    bpy.context.scene.collection.children.link(coll)
    for o in operands:
        for c in list(o.users_collection):
            c.objects.unlink(o)
        coll.objects.link(o)
    md = target.modifiers.new("b", "BOOLEAN")
    md.operation = op
    md.solver = "EXACT"
    md.operand_type = "COLLECTION"
    md.collection = coll
    try:
        md.material_mode = "TRANSFER"
    except Exception:
        pass
    bpy.context.view_layer.objects.active = target
    for o in bpy.context.view_layer.objects:
        if o is not None:
            o.select_set(False)
    target.select_set(True)
    bpy.ops.object.modifier_apply(modifier=md.name)
    for o in list(coll.objects):
        bpy.data.objects.remove(o, do_unlink=True)
    bpy.data.collections.remove(coll)
    return target


def union(target, operands):
    return apply_bool(target, operands, "UNION")


def diff(target, operands):
    return apply_bool(target, operands, "DIFFERENCE")


# ------------------------------------------------------------------------------------------------ finishing
def finish(ob, damp=False, uvscale=1.0):
    """merge-by-distance, world-scale box UVs (1 unit = 1 m), damp vertex colour, closedness check"""
    me = ob.data
    bm = bmesh.new(); bm.from_mesh(me)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=0.0002)
    bmesh.ops.dissolve_degenerate(bm, edges=bm.edges, dist=0.0002)
    uv = bm.loops.layers.uv.new("UVMap")
    col = bm.loops.layers.float_color.new("Col") if hasattr(bm.loops.layers, "float_color") else None
    for f in bm.faces:
        n = f.normal
        ax = max(range(3), key=lambda i: abs(n[i]))
        for l in f.loops:
            p = l.vert.co
            if ax == 1:
                u, v = (p.x if n.y < 0 else -p.x), p.z
            elif ax == 0:
                u, v = (-p.y if n.x < 0 else p.y), p.z
            else:
                u, v = p.x, (p.y if n.z > 0 else -p.y)
            l[uv].uv = (u * uvscale, v * uvscale)
            if col is not None:
                g = max(0.0, min(1.0, 1.0 - p.z / 1.3)) if damp else 0.0
                l[col] = (1.0, g, 0.0, 1.0)
    dial = ob.get("dial")
    if dial:
        cx, cy, zc, r = dial
        mi = [i for i, m in enumerate(me.materials) if m is not None and m.name.startswith("ClockFace")]
        for f in bm.faces:
            if f.material_index not in mi:
                continue
            n = f.normal
            for l in f.loops:
                p = l.vert.co
                if abs(n.y) >= abs(n.x):
                    a = (p.x - cx) if n.y < 0 else (cx - p.x)
                else:
                    a = (cy - p.y) if n.x < 0 else (p.y - cy)
                if SWAP:
                    a = -a
                l[uv].uv = (0.5 + a / (2 * r), 0.5 + (p.z - zc) / (2 * r))
    if SWAP:
        # UE convention (verified on import 2026-12-11: arcade bbox): Interchange glTF maps Blender (x, y, z) -> UE (x, -y, z).
        # Pre-mirror y (and flip the winding, it is a mirror) so the imported mesh has UE-local coordinates == the kit layout
        # frame numbers (x along the facade, y inward). (The earlier x/y swap assumed (y, x, z) and came in rotated -90.)
        for v in bm.verts:
            v.co = (v.co.x, -v.co.y, v.co.z)
        bmesh.ops.reverse_faces(bm, faces=bm.faces)
    bm.to_mesh(me)
    nb = sum(1 for e in bm.edges if not e.is_manifold)
    nt = sum(len(f.verts) - 2 for f in bm.faces)
    bm.free()
    return nb == 0, nt


def export(ob, path, extra_objs=()):
    for o in bpy.context.view_layer.objects:
        if o is not None:
            o.select_set(False)
    ob.select_set(True)
    for e in extra_objs:
        e.select_set(True)
    bpy.context.view_layer.objects.active = ob
    kw = dict(filepath=path, export_format="GLB", use_selection=True, export_apply=True, export_yup=True)
    try:
        bpy.ops.export_scene.gltf(**kw, export_vertex_color="ACTIVE", export_all_vertex_colors=False)
    except TypeError:
        try:
            bpy.ops.export_scene.gltf(**kw, export_colors=True)
        except TypeError:
            bpy.ops.export_scene.gltf(**kw)


def slots_of(ob):
    return [m.name for m in ob.data.materials if m is not None]


def cleanup_unused_slots(ob):
    """drop material slots no face uses (booleans add slots of operands whose faces were all removed)"""
    me = ob.data
    used = set(p.material_index for p in me.polygons)
    keep = [i for i in range(len(me.materials)) if i in used]
    remap = {old: new for new, old in enumerate(keep)}
    mats = [me.materials[i] for i in keep]
    idx = [remap[p.material_index] for p in me.polygons]
    # NB: Mesh.materials.clear() resets every face's material_index to 0 (Blender 5.2) -> reassign AFTER re-adding
    me.materials.clear()
    for m in mats:
        me.materials.append(m)
    for p, i in zip(me.polygons, idx):
        p.material_index = i


# ------------------------------------------------------------------------------------------------ parts
def surround(prefix, x0, x1, z0, z1, fw=0.17, proj=0.06, sill=True, hood=False, keystone=False, m="Stone", arch=None):
    """stone architrave around an opening [x0,x1] x [z0,z1] on the outer face (y = 0)"""
    objs = []
    yb = 0.03   # bury into the wall
    if arch is None:
        objs.append(box(prefix + "sl", x0 - fw, x0, -proj, yb, z0, z1 + fw, m))
        objs.append(box(prefix + "sr", x1, x1 + fw, -proj, yb, z0, z1 + fw, m))
        objs.append(box(prefix + "st", x0 - fw, x1 + fw, -proj, yb, z1, z1 + fw, m))
    else:
        zs = arch
        outer = arch_poly(x0 - fw, x1 + fw, z0, zs, 16)
        inner = arch_poly(x0, x1, z0 - 0.01, zs, 16)
        a = prism_xz(prefix + "ao", outer, -proj, yb, m)
        b = prism_xz(prefix + "ai", inner, -proj - 0.05, yb + 0.05, m)
        diff(a, [b])
        objs.append(a)
    if sill:
        objs.append(box(prefix + "sill", x0 - fw - 0.06, x1 + fw + 0.06, -proj - 0.07, 0.14, z0 - 0.09, z0 + 0.0, m))
    if hood:
        top = z1 + fw
        objs.append(prism_yz(prefix + "hood", [(yb, top), (-proj - 0.02, top), (-proj - 0.14, top + 0.12), (-proj - 0.14, top + 0.2),
                                                (yb, top + 0.2)], x0 - fw - 0.12, x1 + fw + 0.12, m))
    if keystone:
        cx = (x0 + x1) / 2.0
        zt = (arch + (x1 - x0) / 2.0) if arch is not None else z1
        objs.append(box(prefix + "key", cx - 0.14, cx + 0.14, -proj - 0.04, yb, zt - 0.1, zt + fw + 0.12, m))
    return objs


def window_frame(prefix, x0, x1, z0, z1, ydepth=0.16, fd=0.08, fw=0.07, mullion=True, transom=True, m="Frame",
                 arch=None):
    """frame ring inside the opening at depth ydepth (overlaps the reveal by 1 cm); returns (objs, glass rect)"""
    objs = []
    ya, yb = ydepth - fd / 2, ydepth + fd / 2
    e = 0.01
    if arch is None:
        objs.append(box(prefix + "fl", x0 - e, x0 + fw, ya, yb, z0 - e, z1 + e, m))
        objs.append(box(prefix + "fr", x1 - fw, x1 + e, ya, yb, z0 - e, z1 + e, m))
        objs.append(box(prefix + "fb", x0 - e, x1 + e, ya, yb, z0 - e, z0 + fw, m))
        objs.append(box(prefix + "ft", x0 - e, x1 + e, ya, yb, z1 - fw, z1 + e, m))
        top = z1
    else:
        outer = arch_poly(x0 - e, x1 + e, z0 - e, arch, 16)
        inner = arch_poly(x0 + fw, x1 - fw, z0 + fw, arch, 16)
        a = prism_xz(prefix + "fa", outer, ya, yb, m)
        b = prism_xz(prefix + "fi", inner, ya - 0.05, yb + 0.05, m)
        diff(a, [b])
        objs.append(a)
        top = arch + (x1 - x0) / 2.0
    if mullion and (x1 - x0) > 0.7:
        cx = (x0 + x1) / 2.0
        objs.append(box(prefix + "mu", cx - fw * 0.45, cx + fw * 0.45, ya + 0.01, yb - 0.01, z0, (arch if arch else z1), m))
    if transom and (z1 - z0) > 1.5:
        zt = (arch if arch is not None else z0 + (z1 - z0) * 0.72)
        objs.append(box(prefix + "tr", x0, x1, ya + 0.01, yb - 0.01, zt - fw * 0.45, zt + fw * 0.45, m))
    glass = [x0 + fw * 0.5, ydepth - 0.006, z0 + fw * 0.5, x1 - fw * 0.5, ydepth + 0.006, top - fw * 0.5]
    return objs, glass


def child_box(kind, mesh, x0, y0, z0, x1, y1, z1, **kw):
    d = {"kind": kind, "mesh": mesh, "o": [round(x0, 4), round(y0, 4), round(z0, 4)],
         "size": [round(x1 - x0, 4), round(y1 - y0, 4), round(z1 - z0, 4)]}
    d.update(kw)
    return d


# ------------------------------------------------------------------------------------------------ module builders
def opening_dims(w, h, kind, fam):
    """(width, sill z, head z) of a window opening"""
    ow = {2.8: 1.1, 3.2: 1.2, 4.0: 1.4, 4.4: 1.5}.get(round(w, 1), max(0.9, min(1.6, w * 0.38)))
    if kind.startswith("g_"):
        sill = 0.95 if h < 4.0 else 1.05
        head = min(h - 0.75, sill + (2.4 if fam == "civic" else 2.2))
    else:
        sill = 0.9 if fam != "civic" else 0.85
        head = min(h - 0.45, sill + (1.9 if h <= 3.3 else 2.35))
    return ow, sill, head


def build_wall(key, e):
    fam, kind, _ = key.split("/")
    w, t, h = e["size"]
    ground = kind.startswith("g_") or kind in ("arcade", "garage")
    base_kind = kind[2:] if kind.startswith("g_") else kind
    town = fam in ("town", "civic")
    rend = "Rustic" if base_kind == "window_rustic" else ("Precast" if fam == "precast" else "Render")
    wall = box("wall", 0, w, 0, t, 0, h, rend, "Inner")
    adds, cuts, frames, children = [], [], [], []
    seedv = sum(ord(c) for c in key)
    # ---- horizontal bands (town / civic): plinth on the ground storey, string course at the bottom of upper storeys
    if town:
        if ground:
            adds.append(box("plinth", -0.0, w, -0.05, 0.05, 0, 0.55, "Stone"))
            adds.append(prism_yz("plinthcap", [(0.05, 0.55), (-0.05, 0.55), (-0.09, 0.59), (-0.09, 0.64), (0.05, 0.64)], 0, w, "Stone"))
        else:
            adds.append(prism_yz("string", [(0.05, 0.0), (-0.07, 0.0), (-0.07, 0.12), (-0.03, 0.18), (0.05, 0.18)], 0, w, "Stone"))
    if fam == "modern" and not ground:
        adds.append(box("band", 0, w, -0.03, 0.05, 0, 0.12, "Panel"))
    # ---- openings by kind
    if base_kind in ("window", "window_balcony", "window_rustic"):
        ow, sill, head = opening_dims(w, h, kind, fam)
        if base_kind == "window_balcony":
            sill = 0.25 if not ground else sill
            head = min(h - 0.45, sill + 2.45)
        x0, x1 = (w - ow) / 2.0, (w + ow) / 2.0
        arch = None
        if base_kind == "window_rustic" or (fam == "civic" and ground):
            arch = head - ow / 2.0
        if fam == "precast":
            pass
        elif town:
            adds += surround("w", x0, x1, sill, head, fw=0.17 if fam == "town" else 0.22, proj=0.06 if fam == "town" else 0.08,
                             sill=(base_kind != "window_balcony"), hood=(fam == "civic" and not ground) or (seedv % 3 == 0 and not ground),
                             keystone=(arch is not None) or (fam == "civic" and not ground), arch=arch)
        if arch is not None:
            cuts.append(prism_xz("cut", arch_poly(x0, x1, sill, arch, 16), -0.3, t + 0.3, "Stone" if town else rend))
        else:
            cuts.append(box("cut", x0, x1, -0.3, t + 0.3, sill, head, "Stone" if fam == "civic" else rend))
        fo, glass = window_frame("f", x0, x1, sill, head, arch=arch, transom=(base_kind != "window_balcony"))
        frames += fo
        children.append(child_box("glass", "glass_pane", glass[0], glass[1], glass[2], glass[3], glass[4], glass[5]))
        if town and base_kind == "window":
            # shutters (optional child, seeded by kit.py): two leaves folded flat against the wall, outside the surround
            sw = ow / 2.0
            fw_ = 0.17 if fam == "town" else 0.22
            children.append(child_box("shutter", "shutter_leaf", x0 - fw_ - sw - 0.02, -0.12, sill + 0.02, x0 - fw_ - 0.02, -0.08,
                                      head - 0.02, optional="shutters"))
            children.append(child_box("shutter", "shutter_leaf", x1 + fw_ + 0.02, -0.12, sill + 0.02, x1 + fw_ + sw + 0.02, -0.08,
                                      head - 0.02, optional="shutters"))
        if base_kind == "window_balcony":
            children.append(child_box("balcony", "balcony_slab", 0.1, -1.0, -0.22, w - 0.1, 0.05, -0.02))
            children.append(child_box("railing", "balcony_rail", 0.12, -0.98, -0.02, w - 0.12, -0.92, 1.0))
    elif base_kind == "window_secure":
        # armoury: high strip window with a welded steel bar grille, steel lintel
        ow = min(1.6, w * 0.55)
        x0, x1 = (w - ow) / 2.0, (w + ow) / 2.0
        sill, head = h - 1.55, h - 0.65
        cuts.append(box("cut", x0, x1, -0.3, t + 0.3, sill, head, rend))
        adds.append(box("lint", x0 - 0.15, x1 + 0.15, -0.06, 0.05, head, head + 0.2, "Metal"))
        adds.append(box("sillp", x0 - 0.08, x1 + 0.08, -0.08, 0.05, sill - 0.08, sill, "Metal"))
        fo, glass = window_frame("f", x0, x1, sill, head, ydepth=0.18, fd=0.06, fw=0.05, mullion=False, transom=False, m="Metal")
        frames += fo
        nb = max(3, int(ow / 0.12))
        for i in range(1, nb):
            xb = x0 + ow * i / nb
            frames.append(box("bar%d" % i, xb - 0.011, xb + 0.011, 0.05, 0.072, sill - 0.01, head + 0.01, "Metal"))
        for zb in (sill + 0.3, head - 0.3):
            frames.append(box("rail%.2f" % zb, x0 - 0.01, x1 + 0.01, 0.045, 0.078, zb - 0.02, zb + 0.02, "Metal"))
        children.append(child_box("glass", "glass_pane", *glass))
    elif base_kind == "door":
        dw = 1.5 if w >= 3.6 else (1.3 if w >= 3.0 else 1.1)
        if fam == "precast":
            dw = 2.0
        x0, x1 = (w - dw) / 2.0, (w + dw) / 2.0
        dh = min(h - 0.5, 2.9 if h >= 4.0 else 2.4)
        z0 = 0.0
        if town:
            arch = (dh - dw / 2.0) if fam == "civic" else None
            adds += surround("d", x0, x1, z0, dh, fw=0.24, proj=0.08, sill=False, hood=(fam == "civic"), keystone=True, arch=arch)
            # step
            adds.append(box("step", x0 - 0.3, x1 + 0.3, -0.35, 0.05, 0, 0.16, "Stone"))
            if arch is not None:
                cuts.append(prism_xz("cut", arch_poly(x0, x1, z0 + 0.16, arch, 16), -0.3, t + 0.3, "Stone"))
                top = arch + dw / 2.0
            else:
                cuts.append(box("cut", x0, x1, -0.3, t + 0.3, z0 + 0.16, dh, "Stone" if fam == "civic" else rend))
                top = dh
            # door leaves (child) + fanlight glass above the transom
            tz = min(top - 0.45, 2.45)
            frames.append(box("dtr", x0, x1, 0.2, 0.3, tz - 0.05, tz + 0.05, "Frame"))
            frames.append(box("dfl", x0 - 0.01, x0 + 0.06, 0.2, 0.3, 0.16, top, "Frame"))
            frames.append(box("dfr", x1 - 0.06, x1 + 0.01, 0.2, 0.3, 0.16, top, "Frame"))
            children.append(child_box("door", "door_leaf", x0 + 0.06, 0.22, 0.16, x1 - 0.06, 0.28, tz - 0.05))
            children.append(child_box("glass", "glass_pane", x0 + 0.06, 0.244, tz + 0.05, x1 - 0.06, 0.256,
                                      top - (0.05 if arch is None else 0.1)))
        else:
            cuts.append(box("cut", x0, x1, -0.3, t + 0.3, 0.0, dh, rend))
            fo, glass = window_frame("df", x0, x1, 0.0, dh, ydepth=0.12, mullion=True, transom=True, m="Frame")
            frames += fo
            children.append(child_box("glass", "glass_pane", *glass))
            if fam == "precast":
                children.append(child_box("canopy", "canopy_slab", x0 - 0.8, -1.6, dh + 0.25, x1 + 0.8, 0.05, dh + 0.45))
    elif base_kind == "shopfront":
        x0, x1 = 0.42, w - 0.42
        z0, z1 = 0.5, min(h - 0.95, 3.25)
        cuts.append(box("cut", x0, x1, -0.3, t + 0.3, z0, z1, "Frame"))
        # pilasters + fascia (sign plate) + cornice over the fascia
        adds.append(box("pl", 0.0, 0.42, -0.1, 0.05, 0.0, z1 + 0.85, "Stone"))
        adds.append(box("pr", w - 0.42, w, -0.1, 0.05, 0.0, z1 + 0.85, "Stone"))
        adds.append(box("fascia", 0.3, w - 0.3, -0.16, 0.05, z1 + 0.05, z1 + 0.7, "Frame"))
        adds.append(prism_yz("fc", [(0.05, z1 + 0.7), (-0.18, z1 + 0.7), (-0.24, z1 + 0.78), (-0.24, z1 + 0.85), (0.05, z1 + 0.85)],
                             0.25, w - 0.25, "Stone"))
        adds.append(box("riser", x0, x1, -0.06, 0.1, 0.0, z0, "Frame"))
        n = 3 if (x1 - x0) > 2.4 else 2
        fw = 0.08
        frames.append(box("sfb", x0, x1, 0.1, 0.2, z0, z0 + fw, "Frame"))
        frames.append(box("sft", x0, x1, 0.1, 0.2, z1 - fw, z1, "Frame"))
        frames.append(box("sfl", x0, x0 + fw, 0.1, 0.2, z0, z1, "Frame"))
        frames.append(box("sfr", x1 - fw, x1, 0.1, 0.2, z0, z1, "Frame"))
        for i in range(1, n):
            xm = x0 + (x1 - x0) * i / n
            frames.append(box("sfm%d" % i, xm - fw / 2, xm + fw / 2, 0.1, 0.2, z0, z1, "Frame"))
        frames.append(box("sftr", x0, x1, 0.11, 0.19, z1 - 0.6, z1 - 0.6 + fw, "Frame"))
        children.append(child_box("glass", "glass_shop", x0 + fw / 2, 0.144, z0 + fw / 2, x1 - fw / 2, 0.156, z1 - fw / 2))
        children.append(child_box("sign", "sign_plate", 0.5, -0.19, z1 + 0.12, w - 0.5, -0.16, z1 + 0.63, optional="signs"))
    elif base_kind == "arcade":
        pw = 0.45
        x0, x1 = pw, w - pw
        span = x1 - x0
        zs = min(h - 0.9 - span / 2.0, 3.0)
        civ = fam == "civic"
        cuts.append(prism_xz("cut", arch_poly(x0, x1, -0.5, zs, 18), -0.3, t + 0.3, "Stone" if civ else rend))
        # impost bands, archivolt, plinths on the piers
        adds.append(box("ipl", -0.0, x0 + 0.06, -0.08, 0.05, zs - 0.22, zs, "Stone"))
        adds.append(box("ipr", x1 - 0.06, w, -0.08, 0.05, zs - 0.22, zs, "Stone"))
        ao = prism_xz("arv", arch_poly(x0 - 0.25, x1 + 0.25, zs - 0.01, zs, 18), -0.07, 0.03, "Stone")
        ai = prism_xz("arvi", arch_poly(x0, x1, zs - 0.3, zs, 18), -0.2, 0.2, "Stone")
        diff(ao, [ai])
        adds.append(ao)
        adds.append(box("kst", w / 2 - 0.16, w / 2 + 0.16, -0.1, 0.03, zs + span / 2.0 - 0.1, zs + span / 2.0 + 0.35, "Stone"))
        adds.append(box("ppl", 0, x0 + 0.04, -0.06, 0.05, 0, 0.5, "Stone"))
        adds.append(box("ppr", x1 - 0.04, w, -0.06, 0.05, 0, 0.5, "Stone"))
        if civ:
            wall.data.materials[0] = mat("Stone")
    elif base_kind == "ribbon":
        if fam == "precast":
            # 1.5 m panel grid: openings between projecting fins
            np_ = max(1, int(round(w / 1.5)))
            pw = w / np_
            sill, head = 0.95, min(h - 0.55, 2.3)
            for i in range(np_):
                xa, xb = i * pw + 0.09, (i + 1) * pw - 0.09
                cuts.append(box("cut%d" % i, xa, xb, -0.3, t + 0.3, sill, head, "Precast"))
                fo, glass = window_frame("f%d" % i, xa, xb, sill, head, ydepth=0.12, fd=0.06, fw=0.05, mullion=False, transom=False,
                                         m="Metal")
                frames += fo
                children.append(child_box("glass", "glass_pane", *glass))
            for i in range(np_ + 1):
                xf = min(max(i * pw, 0.09), w - 0.09)
                adds.append(box("fin%d" % i, xf - 0.09, xf + 0.09, -0.22, 0.05, 0.0, h, "Precast"))
            # panel joints (2 cm grooves) at the storey line
            cuts.append(box("jt", -0.1, w + 0.1, -0.3, 0.02, h - 0.02, h + 0.1, "Precast"))
        else:
            sill, head = 0.95, min(h - 0.5, 2.35)
            xa, xb = 0.08, w - 0.08
            cuts.append(box("cut", xa, xb, -0.3, t + 0.3, sill, head, "Panel"))
            adds.append(box("sp", 0, w, -0.04, 0.05, 0.12, sill, "Panel"))
            fo, glass = window_frame("f", xa, xb, sill, head, ydepth=0.1, fd=0.06, fw=0.06, mullion=True, transom=False, m="Metal")
            frames += fo
            children.append(child_box("glass", "glass_pane", *glass))
    elif base_kind == "garage":
        x0, x1 = 0.7, w - 0.7
        dh = min(h - 0.6, 3.9)
        cuts.append(box("cut", x0, x1, -0.3, t + 0.3, 0.0, dh, "Precast"))
        adds.append(box("lint", x0 - 0.1, x1 + 0.1, -0.08, 0.05, dh, dh + 0.3, "Metal"))
        children.append(child_box("shutter", "roller_shutter", x0, 0.08, 0.0, x1, 0.16, dh))
    elif base_kind == "plain":
        if fam == "precast":
            cuts.append(box("jt", -0.1, w + 0.1, -0.3, 0.02, h - 0.02, h + 0.1, "Precast"))
            nj = max(1, int(round(w / 1.5)))
            for i in range(1, nj):
                xj = w * i / nj
                cuts.append(box("vj%d" % i, xj - 0.01, xj + 0.01, -0.3, 0.02, -0.1, h + 0.1, "Precast"))
    if e.get("secure") or kind in ("g_window_secure",):
        pass
    # ---- assemble: wall + additions, minus openings, plus frames
    union(wall, adds)
    diff(wall, cuts)
    union(wall, frames)
    cleanup_unused_slots(wall)
    return wall, children, ground


def build_gable(key, e):
    fam = key.split("/")[0]
    w, t, rise = e["size"]
    poly = [(0, 0), (w, 0), (w / 2.0, rise)]
    ob = prism_xz("gable", poly, 0, t, "Render")
    # inner face material
    ob.data.materials.append(mat("Inner"))
    for p in ob.data.polygons:
        if p.normal.y > 0.9:
            p.material_index = 1
    adds, cuts, frames, children = [], [], [], []
    # stone copings along both rakes (parapet gable) + kneelers
    pitch = math.atan2(rise, w / 2.0)
    cw, ch = 0.32, 0.45
    for side in (0, 1):
        # coping as a prism along the rake: build in a local frame then place with a hull
        if side == 0:
            a, b = (0.0, 0.0), (w / 2.0, rise)
        else:
            a, b = (w, 0.0), (w / 2.0, rise)
        nx, nz = -(b[1] - a[1]), (b[0] - a[0])
        L = math.hypot(nx, nz); nx, nz = nx / L, nz / L
        if nz < 0:
            nx, nz = -nx, -nz
        pts = []
        for (px, pz) in (a, b):
            for off in (0.0, ch):
                for y in (-0.06, t + 0.06):
                    pts.append((px + nx * (off - 0.05), y, pz + nz * (off - 0.05)))
        adds.append(hull_obj("cop%d" % side, pts, "Stone"))
    adds.append(box("kl", -0.06, 0.45, -0.06, t + 0.06, -0.05, 0.3, "Stone"))
    adds.append(box("kr", w - 0.45, w + 0.06, -0.06, t + 0.06, -0.05, 0.3, "Stone"))
    if rise > 2.6 and fam in ("town", "civic"):
        ow, oh = 0.75, 0.95
        x0, x1 = (w - ow) / 2.0, (w + ow) / 2.0
        z0 = max(0.7, rise * 0.32)
        adds += surround("g", x0, x1, z0, z0 + oh, fw=0.14, proj=0.05, sill=True)
        cuts.append(box("cut", x0, x1, -0.3, t + 0.3, z0, z0 + oh, "Render"))
        fo, glass = window_frame("gf", x0, x1, z0, z0 + oh, transom=False)
        frames += fo
        children.append(child_box("glass", "glass_pane", *glass))
    union(ob, adds)
    diff(ob, cuts)
    union(ob, frames)
    cleanup_unused_slots(ob)
    return ob, children, False


def build_cornice(key, e):
    fam = key.split("/")[0]
    w, d, ch = e["size"]
    pr = d - 0.12
    civ = fam == "civic"
    prof = [(d, 0.0), (pr, 0.0), (pr - 0.05, 0.06), (pr - 0.08, 0.1), (pr * 0.55, ch * 0.42), (pr * 0.4, ch * 0.5),
            (0.04, ch * 0.62), (0.0, ch * 0.7), (0.0, ch * 0.86), (0.05, ch * 0.9), (0.05, ch), (d, ch)]
    if civ:
        prof = [(d, 0.0), (pr, 0.0), (pr - 0.04, 0.05), (pr - 0.04, 0.12), (pr - 0.1, 0.16), (pr * 0.5, ch * 0.4),
                (pr * 0.35, ch * 0.45), (0.03, ch * 0.6), (0.0, ch * 0.68), (0.0, ch * 0.88), (0.06, ch * 0.92), (0.06, ch), (d, ch)]
    # profile is (y, z) with y measured from the outermost plane (0) into the building (d)
    ob = prism_yz("cornice", list(reversed(prof)), 0, w, "Stone")
    if civ:
        # dentils under the corona
        dents = []
        n = max(2, int(w / 0.22))
        for i in range(n):
            x = (i + 0.5) * w / n
            dents.append(box("dn%d" % i, x - 0.05, x + 0.05, pr * 0.62, pr + 0.01, ch * 0.30, ch * 0.42, "Stone"))
        union(ob, dents)
    cleanup_unused_slots(ob)
    return ob, [], False


def roof_slab(name, w, L, thick, m, ridge_cap=True, eaves=True, clip=None):
    """sloped roof panel in its own frame: x along the ridge (0..w), y up the slope (0..L), z = normal (0..thick).
    clip: polygon [(x, y)] in the panel plane (hip trims); default = the full rectangle."""
    poly = clip or [(0, 0), (w, 0), (w, L), (0, L)]
    ob = prism_xy(name, poly, 0.0, thick, m)
    adds = []
    if eaves:
        # fascia board + half-round gutter along the eaves edge (y = 0)
        xs = [p[0] for p in poly if abs(p[1]) < 1e-6]
        if len(xs) >= 2:
            xa, xb = min(xs), max(xs)
            if xb - xa > 0.05:
                adds.append(box("fascia", xa, xb, -0.03, 0.06, -0.18, thick, "Frame"))
                g = prism_yz("gutter", [(-0.03, -0.12), (-0.08, -0.15), (-0.16, -0.13), (-0.19, -0.06), (-0.19, 0.0), (-0.03, 0.0)],
                             xa, xb, "Metal")
                adds.append(g)
    if ridge_cap:
        ys = [p for p in poly if abs(p[1] - L) < 1e-6]
        if len(ys) >= 2:
            xa, xb = min(p[0] for p in ys), max(p[0] for p in ys)
            if xb - xa > 0.05:
                adds.append(prism_yz("cap", [(L - 0.18, thick - 0.02), (L + 0.02, thick - 0.02), (L + 0.02, thick + 0.12),
                                             (L - 0.06, thick + 0.16), (L - 0.18, thick + 0.1)], xa, xb, m))
    union(ob, adds)
    return ob


def hip_caps(edges, thick, m):
    """ridge tiles along sloped hip edges [(p0, p1)] in the panel frame (x, y in-plane, z normal)"""
    out = []
    for (p0, p1) in edges:
        dx, dy = p1[0] - p0[0], p1[1] - p0[1]
        L = math.hypot(dx, dy)
        nx, ny = -dy / L * 0.13, dx / L * 0.13
        pts = []
        for (px, py) in (p0, p1):
            for s in (-1, 1):
                pts.append((px + s * nx, py + s * ny, thick - 0.03))
                pts.append((px + s * nx * 0.6, py + s * ny * 0.6, thick + 0.12))
            pts.append((px, py, thick + 0.16))
        out.append(hull_obj("hipcap", pts, m))
    return out


def build_roof(key, e):
    parts = key.split("/")
    kindm = parts[1]
    kind, m = kindm.split("_", 1) if "_" in kindm else (kindm, "tile")
    M = {"tile": "RoofTile", "slate": "Slate", "copper": "Copper", "concrete": "Concrete"}.get(m, "RoofTile")
    w, L, th = e["size"]
    ch = []
    if kind == "slope":
        ob = roof_slab("slope", w, L, th, M)
    elif kind in ("hipL", "hipR"):
        ob = roof_slab("hip", w, L, th, M, clip=e["clip"], ridge_cap=False)
    elif kind == "hipend":
        cl = e["clip"]
        ob = roof_slab("hipend", w, L, th, M, clip=cl, ridge_cap=False)
        union(ob, hip_caps([(cl[0], cl[2]), (cl[1], cl[2])], th, M))
    elif kind.startswith("mansard"):
        ob = roof_slab("mansard", w, L, th, M, ridge_cap=False, clip=e.get("clip"))
        # top edge: lead flashing roll where the steep face meets the upper deck
        ys = [p for p in (e.get("clip") or [(0, 0), (w, 0), (w, L), (0, L)]) if abs(p[1] - L) < 1e-4]
        if len(ys) >= 2:
            xa, xb = min(p[0] for p in ys), max(p[0] for p in ys)
            union(ob, [box("roll", xa, xb, L - 0.12, L + 0.04, th - 0.02, th + 0.08, "Metal")])
        if "D" in kind:
            # dormer window through the steep face: stone surround + frame + glass child (panel frame: y up the slope)
            ow = min(1.2, w * 0.34)
            x0, x1 = (w - ow) / 2.0, (w + ow) / 2.0
            ya, yb = 0.45, min(L - 0.4, 0.45 + 1.7)
            fr = [box("dsl", x0 - 0.16, x0, ya - 0.1, yb + 0.12, th - 0.02, th + 0.12, "Stone"),
                  box("dsr", x1, x1 + 0.16, ya - 0.1, yb + 0.12, th - 0.02, th + 0.12, "Stone"),
                  box("dst", x0 - 0.22, x1 + 0.22, yb, yb + 0.22, th - 0.02, th + 0.2, "Stone"),
                  box("dsb", x0 - 0.2, x1 + 0.2, ya - 0.12, ya, th - 0.02, th + 0.16, "Stone")]
            union(ob, fr)
            diff(ob, [box("dcut", x0, x1, ya, yb, -0.5, th + 0.5, "Stone")])
            fo = [box("dfl", x0 - 0.01, x0 + 0.06, ya, yb, 0.08, 0.16, "Frame"), box("dfr", x1 - 0.06, x1 + 0.01, ya, yb, 0.08, 0.16, "Frame"),
                  box("dfb", x0, x1, ya - 0.01, ya + 0.06, 0.08, 0.16, "Frame"), box("dft", x0, x1, yb - 0.06, yb + 0.01, 0.08, 0.16, "Frame"),
                  box("dfm", (x0 + x1) / 2 - 0.03, (x0 + x1) / 2 + 0.03, ya, yb, 0.09, 0.15, "Frame")]
            union(ob, fo)
            ch.append(child_box("glass", "glass_pane", x0 + 0.03, ya + 0.03, 0.114, x1 - 0.03, yb - 0.03, 0.126, plane="xy"))
    else:
        ob = roof_slab("roof", w, L, th, M)
    cleanup_unused_slots(ob)
    return ob, ch, False


def cyl(name, cx, cy, z0, z1, r, m, seg=12):
    return prism_xy(name, [(cx + r * math.cos(2 * math.pi * i / seg), cy + r * math.sin(2 * math.pi * i / seg)) for i in range(seg)],
                    z0, z1, m)


def build_downpipe(key, e):
    """downpipe on the wall face (local: wall face y = 0, pipe in front of it), shoe at the foot, hopper + swan neck to the
    gutter line at the eaves"""
    w, d, h = e["size"]
    cx, cy, r = 0.08, -0.11, 0.05
    ob = cyl("pipe", cx, cy, 0.12, h - 0.55, r, "Metal")
    parts = [box("shoe", cx - 0.06, cx + 0.06, cy - 0.16, cy + 0.04, 0.0, 0.16, "Metal"),
             box("hop", cx - 0.1, cx + 0.1, cy - 0.12, cy + 0.08, h - 0.62, h - 0.42, "Metal")]
    for z in [0.9 + 1.8 * i for i in range(int((h - 1.2) / 1.8))]:
        parts.append(box("br%.1f" % z, cx - 0.07, cx + 0.07, cy - 0.065, 0.01, z, z + 0.05, "Metal"))
    # swan neck from the hopper out to the gutter (about 0.5 m in front of the wall at the eaves)
    pts = []
    for (yy, zz) in ((cy, h - 0.45), (-0.5, h + 0.02)):
        for s_ in (-1, 1):
            for t_ in (-1, 1):
                pts.append((cx + s_ * 0.04, yy + t_ * 0.04, zz))
    parts.append(hull_obj("neck", pts, "Metal"))
    union(ob, parts)
    cleanup_unused_slots(ob)
    return ob, [], False


def build_quoin(key, e):
    """alternating long / short stone blocks on a building corner (local: corner at the origin, leg A along +x on the face
    whose outer normal is -y, leg B along +y on the face whose outer normal is -x)"""
    fam, kind = key.split("/")[0], key.split("/")[1]
    _, _, h = e["size"]
    legA = kind in ("quoin", "quoinA")
    legB = kind in ("quoin", "quoinB")
    m = "Stone"
    bh, jt, out, dep = 0.30, 0.022, 0.035, 0.10
    n = max(1, int(round(h / (bh + jt))))
    step = h / n
    blocks = []
    for i in range(n):
        z0, z1 = i * step + jt * 0.5, (i + 1) * step - jt * 0.5
        longA = (i % 2 == 0)
        la = 0.62 if longA else 0.36
        lb = 0.36 if longA else 0.62
        if legA:
            blocks.append(box("qa%d" % i, -out, la, -out, dep, z0, z1, m))
        if legB:
            blocks.append(box("qb%d" % i, -out, dep, -out if not legA else dep - 0.001, lb, z0, z1, m))
        if legA and legB:
            pass
    ob = blocks[0]
    if len(blocks) > 1:
        union(ob, blocks[1:])
    cleanup_unused_slots(ob)
    return ob, [], False


def build_dormer(key, e):
    """gabled dormer standing on a pitched roof (local: x along the ridge, y horizontal into the roof, z up; z = 0 is the
    roof surface under the dormer front)"""
    parts = key.split("/")
    rm = parts[1].split("_", 1)[1] if "_" in parts[1] else "tile"
    M = {"tile": "RoofTile", "slate": "Slate"}.get(rm, "RoofTile")
    pitch = math.radians(float(parts[2]))
    wd, Ld, H = e["size"]
    tp = math.tan(pitch)
    body = prism_yz("body", [(0.0, -0.35), (Ld + 0.35 / tp, H), (0.0, H)], 0.0, wd, "Render")
    ow, z0, z1 = 0.86, 0.32, 1.42
    x0, x1 = (wd - ow) / 2.0, (wd + ow) / 2.0
    adds = surround("w", x0, x1, z0, z1, fw=0.12, proj=0.04, sill=True)
    union(body, adds)
    diff(body, [box("cut", x0, x1, -0.3, 0.6, z0, z1, "Render")])
    fo, glass = window_frame("f", x0, x1, z0, z1, ydepth=0.12, transom=False)
    union(body, fo)
    # roof: two slabs from the eaves to the ridge + a rendered pediment, running back until buried in the main roof
    rise = wd / 2.0 + 0.15
    zr = H + rise
    back = Ld + (rise + 0.3) / tp + 0.3
    ped = prism_yz("ped", [(-0.02, H - 0.05), (back, H - 0.05), (back, zr - 0.05)], 0.0, wd, "Render")
    ped2 = prism_xz("ped2", [(0.0, H - 0.06), (wd, H - 0.06), (wd / 2.0, zr - 0.06)], -0.02, back, "Render")
    roofs = []
    for sgn in (0, 1):
        xa = -0.16 if sgn == 0 else wd + 0.16
        pts = []
        for y in (-0.22, back):
            for dz in (0.0, 0.12):
                pts.append((xa, y, H - 0.08 + dz))
                pts.append((wd / 2.0, y, zr + dz))
        roofs.append(hull_obj("rs%d" % sgn, pts, M))
    union(body, [ped2] + roofs)
    for o in (ped,):
        bpy.data.objects.remove(o, do_unlink=True)
    cleanup_unused_slots(body)
    return body, [child_box("glass", "glass_pane", *glass)], False


def build_simple(key, e):
    """unit-ish blocks built at their exact size: slabs, flat roof decks, parapets, chimneys, massing, tower parts"""
    w, d, h = e["size"]
    fam, kind = key.split("/")[0], key.split("/")[1]
    ch = []
    if kind == "attic":
        ob = box("attic", 0, w, 0, d, 0, h, "Render")
        union(ob, [prism_yz("cap", [(d + 0.04, h - 0.18), (-0.08, h - 0.18), (-0.12, h - 0.1), (-0.12, h), (d + 0.04, h)], 0, w, "Stone")])
    elif kind in ("slab", "soffit", "mass"):
        m = "Concrete" if kind == "slab" else ("Render" if kind == "mass" else "Render")
        ob = box(kind, 0, w, 0, d, 0, h, m)
    elif kind in ("roof_flat",):
        ob = box(kind, 0, w, 0, d, 0, h, "RoofDeck")
    elif kind == "mansard_top":
        ob = box(kind, 0, w, 0, d, 0, h, "RoofDeck")
    elif kind == "roof_hvac":
        # packaged unit on a plinth: casing, louvred side, fan shroud on top, duct to the deck
        ob = box("plinth", 0.1, w - 0.1, 0.1, d - 0.1, 0, 0.12, "Concrete")
        parts = [box("casing", 0.0, w, 0.0, d, 0.12, h - 0.08, "Metal"),
                 box("lid", -0.03, w + 0.03, -0.03, d + 0.03, h - 0.08, h, "Metal"),
                 cyl("fan", w * 0.7, d * 0.5, h - 0.02, h + 0.12, min(d, w) * 0.3, "Metal", seg=20),
                 box("duct", w * 0.12, w * 0.32, d - 0.02, d + 0.25, 0.0, 0.5, "Metal")]
        for i in range(7):
            z = 0.25 + i * (h - 0.5) / 7.0
            parts.append(box("louv%d" % i, w * 0.06, w * 0.5, -0.035, 0.0, z, z + 0.05, "Metal"))
        union(ob, parts)
    elif kind == "roof_hatch":
        ob = box("curb", 0, w, 0, d, 0, h - 0.06, "Concrete")
        union(ob, [box("lid", -0.04, w + 0.04, -0.04, d + 0.04, h - 0.06, h, "Metal"),
                   box("hinge", 0.1, w - 0.1, d + 0.02, d + 0.06, h - 0.1, h - 0.02, "Metal")])
    elif kind == "roof_vent":
        ob = cyl("pipe", w / 2, d / 2, 0, h - 0.12, w * 0.32, "Metal", seg=14)
        union(ob, [cyl("flash", w / 2, d / 2, 0, 0.08, w * 0.5, "Metal", seg=14),
                   cyl("cowl", w / 2, d / 2, h - 0.14, h, w * 0.5, "Metal", seg=14)])
    elif kind in ("parapet",):
        m = "Precast" if fam == "precast" else ("Panel" if fam == "modern" else "Render")
        ob = box("parapet", 0, w, 0, d, 0, h, m)
        union(ob, [box("coping", -0.0, w, -0.05, d + 0.05, h - 0.06, h + 0.02, "Metal")])
    elif kind == "chimney":
        ob = box("chim", 0, w, 0, d, 0, h, "Brick")
        union(ob, [box("cap", -0.06, w + 0.06, -0.06, d + 0.06, h - 0.12, h, "Stone"),
                   box("pot1", w * 0.25 - 0.09, w * 0.25 + 0.09, d * 0.5 - 0.09, d * 0.5 + 0.09, h - 0.05, h + 0.35, "RoofTile"),
                   box("pot2", w * 0.7 - 0.09, w * 0.7 + 0.09, d * 0.5 - 0.09, d * 0.5 + 0.09, h - 0.05, h + 0.3, "RoofTile")])
    elif kind in ("balustrade",):
        ob = box("bal", 0, w, 0, d, 0, 0.18, "Stone")
        n = max(2, int(w / 0.28))
        posts = []
        for i in range(n):
            x = (i + 0.5) * w / n
            posts.append(box("bp%d" % i, x - 0.055, x + 0.055, d * 0.5 - 0.055, d * 0.5 + 0.055, 0.17, h - 0.12, "Stone"))
        posts.append(box("rail", 0, w, -0.02, d + 0.02, h - 0.13, h, "Stone"))
        posts.append(box("pe0", 0, 0.3, 0, d, 0.1, h - 0.1, "Stone"))
        posts.append(box("pe1", w - 0.3, w, 0, d, 0.1, h - 0.1, "Stone"))
        union(ob, posts)
    elif kind in ("terrace", "balcony", "tower_gallery"):
        ob = box(kind, 0, w, 0, d, 0, h, "Paving")
    elif kind in ("tower_rail", "balcony_rail"):
        ob = rail_obj(w, d, h)
    elif kind == "tower_shaft":
        ob = tower_shaft(w, d, h)
    elif kind == "tower_clock":
        ob = tower_clock(w, d, h)
    elif kind == "tower_spire":
        ob = tower_spire(w, d, h)
    else:
        ob = box(kind, 0, w, 0, d, 0, h, "Render")
    cleanup_unused_slots(ob)
    return ob, ch, False


def rail_obj(w, d, h, m="Metal"):
    """wrought-iron railing: top rail + bottom rail + square balusters, closed solids unioned"""
    ob = box("rt", 0, w, 0, max(d, 0.05), h - 0.05, h, m)
    parts = [box("rb", 0, w, 0, max(d, 0.05), 0.05, 0.09, m)]
    n = max(2, int(w / 0.13))
    for i in range(n + 1):
        x = min(w - 0.031, max(0.031, i * w / n))
        parts.append(box("b%d" % i, x - 0.012, x + 0.012, d * 0.5 - 0.012, d * 0.5 + 0.012, 0.0, h - 0.02, m))
    union(ob, parts)
    return ob


def tower_shaft(w, d, h):
    ob = box("shaft", 0, w, 0, d, 0, h, "Render", "Inner")
    adds, cuts, frames = [], [], []
    q = 0.5
    adds += [box("c0", -0.08, q, -0.08, q, 0, h, "Stone"), box("c1", w - q, w + 0.08, -0.08, q, 0, h, "Stone"),
             box("c2", -0.08, q, d - q, d + 0.08, 0, h, "Stone"), box("c3", w - q, w + 0.08, d - q, d + 0.08, 0, h, "Stone")]
    for zz in (h * 0.45, h - 0.4):
        adds.append(box("sc%.1f" % zz, -0.1, w + 0.1, -0.1, d + 0.1, zz, zz + 0.25, "Stone"))
    ow = 1.0
    zs = h * 0.6
    for face in range(4):
        if face in (0, 1):
            x0, x1 = (w - ow) / 2.0, (w + ow) / 2.0
            poly = arch_poly(x0, x1, h * 0.5 + 0.4, zs + 1.2, 14)
            c = prism_xz("tc%d" % face, poly, -0.3 if face == 0 else d - 0.8, 0.8 if face == 0 else d + 0.3, "Stone")
        else:
            y0, y1 = (d - ow) / 2.0, (d + ow) / 2.0
            poly = arch_poly(y0, y1, h * 0.5 + 0.4, zs + 1.2, 14)
            c = prism_yz("tc%d" % face, poly, -0.3 if face == 2 else w - 0.8, 0.8 if face == 2 else w + 0.3, "Stone")
        cuts.append(c)
    union(ob, adds)
    diff(ob, cuts)
    return ob


def tower_clock(w, d, h):
    ob = box("clock", 0, w, 0, d, 0, h, "Render", "Inner")
    adds = [box("cb", -0.12, w + 0.12, -0.12, d + 0.12, h - 0.45, h, "Stone"),
            box("cbb", -0.08, w + 0.08, -0.08, d + 0.08, 0, 0.3, "Stone")]
    q = 0.4
    adds += [box("k0", -0.06, q, -0.06, q, 0, h, "Stone"), box("k1", w - q, w + 0.06, -0.06, q, 0, h, "Stone"),
             box("k2", -0.06, q, d - q, d + 0.06, 0, h, "Stone"), box("k3", w - q, w + 0.06, d - q, d + 0.06, 0, h, "Stone")]
    # clock dials: discs on the four faces (material ClockFace), centre at z = 2.0 (= 28 m when the stage starts at 26 m)
    r = 1.05
    zc = 2.0
    seg = 32
    for face in range(4):
        poly = [(w / 2 + r * math.cos(2 * math.pi * i / seg), zc + r * math.sin(2 * math.pi * i / seg)) for i in range(seg)]
        if face == 0:
            dsc = prism_xz("dial0", poly, -0.08, 0.05, "ClockFace")
        elif face == 1:
            dsc = prism_xz("dial1", poly, d - 0.05, d + 0.08, "ClockFace")
        else:
            polyy = [(d / 2 + r * math.cos(2 * math.pi * i / seg), zc + r * math.sin(2 * math.pi * i / seg)) for i in range(seg)]
            x0, x1 = (-0.08, 0.05) if face == 2 else (w - 0.05, w + 0.08)
            dsc = prism_yz("dial%d" % face, polyy, x0, x1, "ClockFace")
        adds.append(dsc)
    union(ob, adds)
    ob["dial"] = [w / 2.0, d / 2.0, zc, r]
    return ob


def tower_spire(w, d, h):
    """bell-shaped copper roof (square ogee) + lantern finial"""
    cx, cy = w / 2.0, d / 2.0
    prof = [(0.0, 0.0), (0.0, 0.25), (0.12, h * 0.18), (0.32, h * 0.34), (0.42, h * 0.46), (0.47, h * 0.55)]
    rings = []
    for (inset_f, z) in [(0.0, 0.0), (0.0, 0.2), (0.06, h * 0.12), (0.18, h * 0.25), (0.3, h * 0.38), (0.38, h * 0.5), (0.43, h * 0.6)]:
        hw = w * (0.5 - inset_f * 0.95) if inset_f > 0 else w * 0.5
        hd = d * (0.5 - inset_f * 0.95) if inset_f > 0 else d * 0.5
        rings.append((hw, hd, z))
    bm = bmesh.new()
    layers = []
    for (hw, hd, z) in rings:
        layers.append([bm.verts.new((cx + sx * hw, cy + sy * hd, z)) for (sx, sy) in ((-1, -1), (1, -1), (1, 1), (-1, 1))])
    top = bm.verts.new((cx, cy, h * 0.6 + 0.05))
    bm.faces.new(list(reversed(layers[0])))
    for i in range(len(layers) - 1):
        a, b = layers[i], layers[i + 1]
        for k in range(4):
            bm.faces.new((a[k], a[(k + 1) % 4], b[(k + 1) % 4], b[k]))
    for k in range(4):
        bm.faces.new((layers[-1][k], layers[-1][(k + 1) % 4], top))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    ob = new_obj("spire", bm, "Copper")
    # finial: shaft + ball + spike
    fin = [box("fs", cx - 0.09, cx + 0.09, cy - 0.09, cy + 0.09, h * 0.55, h * 0.92, "Metal")]
    seg = 10
    pts = []
    for i in range(seg):
        for j in range(seg // 2 + 1):
            th = 2 * math.pi * i / seg; ph = math.pi * j / (seg // 2)
            pts.append((cx + 0.28 * math.sin(ph) * math.cos(th), cy + 0.28 * math.sin(ph) * math.sin(th), h * 0.8 + 0.28 * math.cos(ph)))
    fin.append(hull_obj("ball", pts, "Copper"))
    fin.append(hull_obj("spike", [(cx - 0.05, cy - 0.05, h * 0.9), (cx + 0.05, cy - 0.05, h * 0.9), (cx + 0.05, cy + 0.05, h * 0.9),
                                  (cx - 0.05, cy + 0.05, h * 0.9), (cx, cy, h)], "Metal"))
    union(ob, fin)
    return ob


# ------------------------------------------------------------------------------------------------ children meshes
def build_child(name, e):
    """generic child meshes at a unit-ish size (kit.py scales them to the child box)"""
    w, d, h = e["size"]
    if name in ("glass_pane", "glass_shop"):
        ob = box(name, 0, w, 0, d, 0, h, "Glass")
        return ob
    if name == "shutter_leaf":
        ob = box(name, 0, w, 0, d, 0, h, "Shutter")
        slats = []
        n = int(h / 0.09)
        for i in range(2, n - 2):
            z = i * h / n
            slats.append(box("sl%d" % i, 0.07, w - 0.07, -0.012, 0.01, z, z + 0.035, "Shutter"))
        frame_cut = [box("cut", 0.07, w - 0.07, -0.05, 0.006, 0.12, h - 0.12, "Shutter")]
        diff(ob, frame_cut)
        union(ob, slats)
        return ob
    if name == "door_leaf":
        ob = box(name, 0, w, 0, d, 0, h, "Door")
        panels = []
        for (xa, xb) in ((0.08, w / 2 - 0.05), (w / 2 + 0.05, w - 0.08)):
            for (za, zb) in ((0.15, h * 0.42), (h * 0.48, h - 0.15)):
                panels.append(box("pn", xa, xb, -0.015, 0.012, za, zb, "Door"))
        union(ob, panels)
        cuts = [box("gap", w / 2 - 0.004, w / 2 + 0.004, -0.05, d * 0.5, 0.02, h - 0.02, "Door")]
        diff(ob, cuts)
        return ob
    if name == "roller_shutter":
        return box(name, 0, w, 0, d, 0, h, "Roller")
    if name == "balcony_slab":
        ob = box(name, 0, w, 0, d, 0, h, "Stone")
        brackets = []
        for x in (0.25, w - 0.45):
            brackets.append(prism_yz("br", [(d - 0.02, 0.0), (d - 0.02, -0.45), (d - 0.12, -0.45), (0.3, -0.02), (0.3, 0.0)],
                                     x, x + 0.2, "Stone"))
        union(ob, brackets)
        return ob
    if name == "balcony_rail":
        ob = rail_obj(w, d, h)
        ends = [box("re0", 0.004, 0.034, 0.01, 0.92, h - 0.047, h - 0.003, "Metal"),
                box("re1", w - 0.034, w - 0.004, 0.01, 0.92, h - 0.047, h - 0.003, "Metal")]
        union(ob, ends)
        return ob
    if name == "sign_plate":
        return box(name, 0, w, 0, d, 0, h, "Sign")
    if name == "canopy_slab":
        return box(name, 0, w, 0, d, 0, h, "Precast")
    return box(name, 0, w, 0, d, 0, h, "Render")


# ------------------------------------------------------------------------------------------------ main
def safe_name(key):
    return "SM_Kit_" + re.sub(r"[^A-Za-z0-9]+", "_", key).strip("_")


def main():
    mods = SPECD["modules"]
    children = SPECD.get("children", {})
    out = {"modules": {}, "children": {}}
    t0 = time.time()
    n = 0
    for key, e in sorted(mods.items()):
        if ONLY and not key.startswith(ONLY):
            continue
        reset()
        fam = key.split("/")[0]
        try:
            if fam == "roof" and e.get("role") == "dormer":
                ob, ch, damp = build_dormer(key, e)
            elif fam == "roof":
                ob, ch, damp = build_roof(key, e)
            elif e.get("role") == "wall":
                ob, ch, damp = build_wall(key, e)
            elif e.get("role") == "gable":
                ob, ch, damp = build_gable(key, e)
            elif e.get("role") == "cornice":
                ob, ch, damp = build_cornice(key, e)
            elif e.get("role") == "trim" and "/downpipe/" in key:
                ob, ch, damp = build_downpipe(key, e)
            elif e.get("role") == "trim":
                ob, ch, damp = build_quoin(key, e)
            elif e.get("role") == "dormer":
                ob, ch, damp = build_dormer(key, e)
            else:
                ob, ch, damp = build_simple(key, e)
        except Exception as ex:
            import traceback; traceback.print_exc()
            print("KITGEN FAIL", key, ex)
            continue
        closed, tris = finish(ob, damp=damp)
        name = safe_name(key)
        ob.name = name; ob.data.name = name
        path = os.path.join(OUT, name + ".glb")
        export(ob, path)
        out["modules"][key] = {"name": name, "file": path, "size": e["size"], "slots": slots_of(ob), "children": ch,
                               "tris": tris, "closed": closed, "role": e.get("role")}
        n += 1
        print("KITGEN %s tris %d closed %s slots %s children %d" % (key, tris, closed, slots_of(ob), len(ch)))
    for cname, e in sorted(children.items()):
        reset()
        ob = build_child(cname, e)
        closed, tris = finish(ob)
        name = "SM_Kit_Part_" + cname
        ob.name = name; ob.data.name = name
        path = os.path.join(OUT, name + ".glb")
        export(ob, path)
        out["children"][cname] = {"name": name, "file": path, "size": e["size"], "slots": slots_of(ob), "tris": tris, "closed": closed}
        print("KITGEN child %s tris %d closed %s" % (cname, tris, closed))
    prev = {}
    po = os.path.join(OUT, "modules_out.json")
    if ONLY and os.path.exists(po):
        prev = json.load(open(po))
        prev.get("modules", {}).update(out["modules"]); prev.get("children", {}).update(out["children"])
        out = prev
    json.dump(out, open(po, "w"), indent=1)
    print("KITGEN DONE %d modules in %.1fs" % (n, time.time() - t0))


reset()
main()
