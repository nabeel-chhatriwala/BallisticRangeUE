# W14 KIT props: shared helpers for the prop GLB builders (props_*.py). Import from a Blender script with
#   import sys, os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from props_lib import *
# Frame: metres, z up, length along +x, front (viewer / street side) faces -y; vehicles: nose to +x.
# finish() joins + applies everything, puts the bottom centre of the bounds at the origin, checks material names,
# downsizes textures, exports SM_Prop_<name>.glb (JPEG, no Draco, Y-up) and records the prop in props_src.json.
import bpy, bmesh, json, math, os, glob, time
from mathutils import Vector, Matrix

OUT = "/mnt/c/Users/confido_employee/ue_assets_w14/kit/gen/props"
REC = os.path.join(OUT, "rec")
SRC_JSON = "/mnt/c/Users/confido_employee/ue_scripts/maps/kit/records/props_src.json"
TEX = "/mnt/c/Users/confido_employee/ue_assets_w14/kit/tex"
CLASSES = ("Glass", "Tyre", "Rubber", "Fabric", "Plastic", "Paper", "Concrete", "Stone", "Ceramic", "Wood", "Plywood",
           "Alumin", "Steel", "CarBody", "Light")


# ------------------------------------------------------------------------------------------------ scene
def reset():
    _img_cache.clear()
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o, do_unlink=True)
    for coll in (bpy.data.meshes, bpy.data.curves, bpy.data.materials, bpy.data.images, bpy.data.cameras,
                 bpy.data.lights, bpy.data.node_groups):
        for x in list(coll):
            try:
                coll.remove(x)
            except Exception:
                pass
    for c in list(bpy.data.collections):
        bpy.data.collections.remove(c)


def link(ob):
    bpy.context.scene.collection.objects.link(ob)
    return ob


# ------------------------------------------------------------------------------------------------ materials
_img_cache = {}


def _img(path, flip_green=False, tint=None, key=None):
    """load an image (packed); optionally flip G (DirectX -> OpenGL normal) or multiply RGB by tint"""
    key = key or (path, flip_green, tuple(tint) if tint else None)
    if key in _img_cache:
        return _img_cache[key]
    im = bpy.data.images.load(path, check_existing=False)
    if flip_green or tint:
        import numpy as np
        w, h = im.size
        px = np.empty(w * h * 4, dtype=np.float32)
        im.pixels.foreach_get(px)
        px = px.reshape(-1, 4)
        if flip_green:
            px[:, 1] = 1.0 - px[:, 1]
        if tint:
            px[:, 0] *= tint[0]; px[:, 1] *= tint[1]; px[:, 2] *= tint[2]
        im.pixels.foreach_set(px.ravel())
        im.pack()
        im.update()
    _img_cache[key] = im
    return im


def texset(name):
    """files of a local CC0 texture set in kit/tex/<name>: dict(color, normal, normal_dx, arm, rough)"""
    d = os.path.join(TEX, name)
    fs = os.listdir(d)
    def f(*subs, avoid=()):
        for s in subs:
            for x in sorted(fs):
                if s in x and not any(a in x for a in avoid) and x.lower().endswith((".jpg", ".png")):
                    return os.path.join(d, x)
        return None
    r = dict(color=f("_Color", "Diffuse", "diff"), normal=f("NormalGL", "nor_gl"), normal_dx=f("NormalDX", "nor_dx"),
             arm=f("_arm"), rough=f("Roughness", "_Rough"))
    return r


def mat(name, color=(0.5, 0.5, 0.5), rough=0.5, metal=0.0, tex=None, tint=None, emission=None, emit_strength=5.0,
        alpha=None, normal_strength=1.0, uv_scale=None):
    """Principled material. name MUST start with a destruction class token + '_' (e.g. 'Steel_Painted').
    tex: a local texture-set name in kit/tex (granite_tile, metal_plate, green_metal_rust, painted_metal_shutter,
    distressed_painted_planks, corrugated_iron, wood_shutter, sandstone_blocks_04, concrete_wall_008, white_stucco_02,
    Concrete031, Bricks101, ...) or a dict(color=path, normal=path(GL), normal_dx=path, arm=path, rough=path).
    tint multiplies the colour texture. Re-calling with the same name returns the existing material."""
    assert name.split("_")[0] in CLASSES and "_" in name, "bad material name %s" % name
    m = bpy.data.materials.get(name)
    if m:
        return m
    m = bpy.data.materials.new(name)
    try:
        m.use_nodes = True
    except Exception:
        pass
    nt = m.node_tree
    b = nt.nodes.get("Principled BSDF")
    b.inputs["Base Color"].default_value = (color[0], color[1], color[2], 1)
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal
    if tex:
        ts = texset(tex) if isinstance(tex, str) else tex
        if ts.get("color"):
            n = nt.nodes.new("ShaderNodeTexImage"); n.image = _img(ts["color"], tint=tint)
            nt.links.new(n.outputs["Color"], b.inputs["Base Color"])
        nimg = None
        if ts.get("normal"):
            nimg = _img(ts["normal"]); nimg.colorspace_settings.name = "Non-Color"
        elif ts.get("normal_dx"):
            nimg = _img(ts["normal_dx"], flip_green=True); nimg.colorspace_settings.name = "Non-Color"
        if nimg:
            n = nt.nodes.new("ShaderNodeTexImage"); n.image = nimg
            nm = nt.nodes.new("ShaderNodeNormalMap"); nm.inputs["Strength"].default_value = normal_strength
            nt.links.new(n.outputs["Color"], nm.inputs["Color"]); nt.links.new(nm.outputs["Normal"], b.inputs["Normal"])
        if ts.get("arm"):
            im = _img(ts["arm"]); im.colorspace_settings.name = "Non-Color"
            n = nt.nodes.new("ShaderNodeTexImage"); n.image = im
            sp = nt.nodes.new("ShaderNodeSeparateColor")
            nt.links.new(n.outputs["Color"], sp.inputs["Color"])
            nt.links.new(sp.outputs["Green"], b.inputs["Roughness"])
            if metal > 0.5:
                nt.links.new(sp.outputs["Blue"], b.inputs["Metallic"])
        elif ts.get("rough"):
            im = _img(ts["rough"]); im.colorspace_settings.name = "Non-Color"
            n = nt.nodes.new("ShaderNodeTexImage"); n.image = im
            nt.links.new(n.outputs["Color"], b.inputs["Roughness"])
    if emission:
        b.inputs["Emission Color"].default_value = (emission[0], emission[1], emission[2], 1)
        b.inputs["Emission Strength"].default_value = emit_strength
    if alpha is not None:
        b.inputs["Alpha"].default_value = alpha
        try:
            m.surface_render_method = "BLENDED"
        except Exception:
            pass
    m["uv_scale"] = uv_scale or 1.0
    return m


# ------------------------------------------------------------------------------------------------ geometry
def _obj(name, bm, m):
    me = bpy.data.meshes.new(name)
    bm.normal_update()
    bm.to_mesh(me); bm.free()
    ob = link(bpy.data.objects.new(name, me))
    if m is not None:
        ob.data.materials.append(m)
    return ob


def bevel(ob, width=0.01, segments=2, angle=35.0, harden=True):
    """add a Bevel modifier (angle limited) + Weighted Normal; applied in finish()"""
    if width <= 0:
        return ob
    md = ob.modifiers.new("bevel", "BEVEL")
    md.width = width; md.segments = segments; md.limit_method = "ANGLE"; md.angle_limit = math.radians(angle)
    md.harden_normals = harden
    md.miter_outer = "MITER_ARC"
    return ob


def smooth(ob, angle=35.0):
    """shade smooth with sharp edges above angle (Blender 4.1+ API)"""
    try:
        bpy.context.view_layer.objects.active = ob
        for o in bpy.context.selected_objects:
            o.select_set(False)
        ob.select_set(True)
        bpy.ops.object.shade_smooth_by_angle(angle=math.radians(angle))
    except Exception:
        for p in ob.data.polygons:
            p.use_smooth = True
    return ob


def box(name, x0, x1, y0, y1, z0, z1, m, bev=0.01, seg=2):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:
        v.co = Vector(((x0 + x1) / 2 + v.co.x * (x1 - x0), (y0 + y1) / 2 + v.co.y * (y1 - y0), (z0 + z1) / 2 + v.co.z * (z1 - z0)))
    ob = _obj(name, bm, m)
    return bevel(ob, min(bev, 0.45 * min(x1 - x0, y1 - y0, z1 - z0)), seg)


def boxc(name, c, s, m, bev=0.01, seg=2, rot=None):
    """box by centre c=(x,y,z) and size s=(sx,sy,sz); rot = euler (rx,ry,rz) radians about the centre"""
    ob = box(name, -s[0] / 2, s[0] / 2, -s[1] / 2, s[1] / 2, -s[2] / 2, s[2] / 2, m, bev, seg)
    ob.location = c
    if rot:
        ob.rotation_euler = rot
    return ob


def cyl(name, p0, p1, r, m, r1=None, verts=24, bev=0.0, seg=2, caps=True):
    """cylinder / cone frustum from point p0 (radius r) to p1 (radius r1 or r)"""
    p0, p1 = Vector(p0), Vector(p1)
    r1 = r if r1 is None else r1
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=caps, cap_tris=False, segments=verts, radius1=r, radius2=r1, depth=1.0)
    for v in bm.verts:
        v.co.z += 0.5
    ob = _obj(name, bm, m)
    d = p1 - p0
    ob.data.transform(Matrix.Translation(p0) @ d.to_track_quat("Z", "Y").to_matrix().to_4x4()
                      @ Matrix.Diagonal((1, 1, d.length, 1)))
    if bev > 0:
        bevel(ob, min(bev, 0.45 * min(r, r1) if min(r, r1) > 0 else bev), seg)
    smooth(ob, 40)
    return ob


def lathe(name, prof, m, verts=32, bev=0.0, z_off=0.0):
    """surface of revolution around z; prof = [(r, z), ...] from bottom to top (r=0 closes the end)"""
    bm = bmesh.new()
    rings = []
    for (r, z) in prof:
        ring = []
        for i in range(verts):
            a = 2 * math.pi * i / verts
            if r <= 1e-6:
                ring = [bm.verts.new((0, 0, z + z_off))]
                break
            ring.append(bm.verts.new((r * math.cos(a), r * math.sin(a), z + z_off)))
        rings.append(ring)
    for ra, rb in zip(rings, rings[1:]):
        if len(ra) == 1 and len(rb) == 1:
            continue
        for i in range(verts):
            j = (i + 1) % verts
            if len(ra) == 1:
                bm.faces.new((ra[0], rb[i], rb[j]))
            elif len(rb) == 1:
                bm.faces.new((ra[i], ra[j], rb[0]))
            else:
                bm.faces.new((ra[i], ra[j], rb[j], rb[i]))
    if len(rings[0]) > 1:
        bm.faces.new(list(reversed(rings[0])))
    if len(rings[-1]) > 1:
        bm.faces.new(rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    ob = _obj(name, bm, m)
    smooth(ob, 40)
    if bev > 0:
        bevel(ob, bev, 2)
    return ob


def tube(name, pts, r, m, verts=12, cap=True, resolution=0):
    """round tube along a polyline pts (poly spline, no smoothing) -> mesh"""
    cu = bpy.data.curves.new(name, "CURVE")
    cu.dimensions = "3D"; cu.bevel_depth = r; cu.bevel_resolution = max(1, verts // 4 - 1)
    cu.use_fill_caps = cap
    sp = cu.splines.new("POLY")
    sp.points.add(len(pts) - 1)
    for p, q in zip(sp.points, pts):
        p.co = (q[0], q[1], q[2], 1)
    ob = link(bpy.data.objects.new(name, cu))
    ob.data.materials.append(m)
    me = bpy.data.meshes.new_from_object(ob.evaluated_get(bpy.context.evaluated_depsgraph_get()))
    bpy.data.objects.remove(ob, do_unlink=True)
    ob = link(bpy.data.objects.new(name, me))
    if not ob.data.materials:
        ob.data.materials.append(m)
    smooth(ob, 50)
    return ob


def bent_tube(name, pts, r, m, bend=0.08, verts=12):
    """tube along a polyline with rounded corners (fillet radius 'bend')"""
    P = [Vector(p) for p in pts]
    out = [P[0]]
    for i in range(1, len(P) - 1):
        a, b, c = P[i - 1], P[i], P[i + 1]
        da, dc = (a - b), (c - b)
        ra, rc = min(bend, da.length / 2), min(bend, dc.length / 2)
        s, e = b + da.normalized() * ra, b + dc.normalized() * rc
        for k in range(7):
            t = k / 6
            out.append((1 - t) ** 2 * s + 2 * (1 - t) * t * b + t ** 2 * e)
    out.append(P[-1])
    return tube(name, [tuple(v) for v in out], r, m, verts)


def prism(name, poly, y0, y1, m, bev=0.005, seg=2):
    """polygon [(x, z), ...] in the xz plane extruded along y from y0 to y1"""
    bm = bmesh.new()
    a = [bm.verts.new((x, y0, z)) for (x, z) in poly]
    b = [bm.verts.new((x, y1, z)) for (x, z) in poly]
    n = len(poly)
    bm.faces.new(a)
    bm.faces.new(list(reversed(b)))
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((a[i], a[j], b[j], b[i]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    ob = _obj(name, bm, m)
    return bevel(ob, bev, seg)


def apply_tf(ob):
    bpy.context.view_layer.update()
    mw = ob.matrix_world.copy()
    if ob.type == "MESH":
        ob.data.transform(mw)
        if mw.determinant() < 0:
            bm = bmesh.new(); bm.from_mesh(ob.data)
            bmesh.ops.reverse_faces(bm, faces=bm.faces, flip_multires=False)
            bm.to_mesh(ob.data); bm.free()
    ob.matrix_world = Matrix.Identity(4)
    return ob


def apply_mods(ob):
    bpy.context.view_layer.update()
    dg = bpy.context.evaluated_depsgraph_get()
    if ob.modifiers:
        me = bpy.data.meshes.new_from_object(ob.evaluated_get(dg), preserve_all_data_layers=True, depsgraph=dg)
        old = ob.data
        ob.modifiers.clear()
        ob.data = me
        if old.users == 0:
            bpy.data.meshes.remove(old)
    return ob


def dup(ob, name=None, loc=None, rot=None, scale=None):
    """linked-free copy (own mesh data), optional extra transform (applied on top of the current one)"""
    bpy.context.view_layer.update()
    o = ob.copy(); o.data = ob.data.copy(); o.name = name or ob.name + "_d"
    link(o)
    if loc or rot or scale:
        m = Matrix.Translation(Vector(loc or (0, 0, 0)))
        if rot:
            from mathutils import Euler
            m = m @ Euler(rot).to_matrix().to_4x4()
        if scale:
            m = m @ Matrix.Diagonal((*scale, 1))
        o.matrix_world = m @ ob.matrix_world
    return o


def mirror_x(ob, name=None):
    """copy mirrored across the x = 0 plane (normals fixed when joined)"""
    o = dup(ob, name)
    o.matrix_world = Matrix.Diagonal((-1, 1, 1, 1)) @ ob.matrix_world
    o["mirrored"] = 1
    return o


def mirror_y(ob, name=None):
    o = dup(ob, name)
    o.matrix_world = Matrix.Diagonal((1, -1, 1, 1)) @ ob.matrix_world
    o["mirrored"] = 1
    return o


def uv_box(ob, scale=1.0):
    """world-scale box-projection UVs (1 UV unit = 1/scale m), per face dominant axis"""
    me = ob.data
    bm = bmesh.new(); bm.from_mesh(me)
    uv = bm.loops.layers.uv.verify()
    for f in bm.faces:
        n = f.normal
        ax = max(range(3), key=lambda i: abs(n[i]))
        a, b = [(1, 2), (0, 2), (0, 1)][ax]
        sgn = 1 if n[ax] >= 0 else -1
        for l in f.loops:
            co = l.vert.co
            u = co[a] * scale
            if (ax == 0 and sgn < 0) or (ax == 1 and sgn > 0):
                u = -u
            l[uv].uv = (u, co[b] * scale)
    bm.to_mesh(me); bm.free()
    one_uv(ob)
    return ob


def one_uv(ob):
    """keep exactly one UV layer, named UVMap (the active one), so joins / glTF export give a single TEXCOORD_0"""
    me = ob.data
    if not me.uv_layers:
        return ob
    keep = me.uv_layers.active or me.uv_layers[0]
    for l in list(me.uv_layers):
        if l != keep:
            me.uv_layers.remove(l)
    me.uv_layers[0].name = "UVMap"
    return ob


def wave_flag(name, w, h, m, waves=1.5, amp=0.06, nx=40, nz=16):
    """flag cloth in the xz plane, x from 0 (hoist) to w, z from 0 to h, wavy in y; UV 0..1"""
    bm = bmesh.new()
    uv = bm.loops.layers.uv.verify()
    V = [[bm.verts.new((w * i / nx, amp * (i / nx) * math.sin(2 * math.pi * waves * i / nx + 0.6 * j / nz),
                        h * j / nz)) for i in range(nx + 1)] for j in range(nz + 1)]
    for j in range(nz):
        for i in range(nx):
            f = bm.faces.new((V[j][i], V[j][i + 1], V[j + 1][i + 1], V[j + 1][i]))
            for l, (a, b) in zip(f.loops, ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1))):
                l[uv].uv = (a / nx, b / nz)
    ob = _obj(name, bm, m)
    so = ob.modifiers.new("solid", "SOLIDIFY"); so.thickness = 0.004; so.offset = 0
    smooth(ob, 80)
    return ob


# ------------------------------------------------------------------------------------------------ finish / export
def tri_count(ob):
    return sum(len(p.vertices) - 2 for p in ob.data.polygons)


def join(objs, name):
    objs = [o for o in objs if o and o.type == "MESH"]
    for o in objs:
        apply_mods(o)
        apply_tf(o)
        one_uv(o)
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    if len(objs) > 1:
        bpy.ops.object.join()
    ob = bpy.context.view_layer.objects.active
    ob.name = name; ob.data.name = name
    purge_loose(ob)
    return ob


def purge_loose(ob):
    """delete vertices / edges not used by any face (Decimate and curve conversion can leave them; they break bounds)"""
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


def bounds(ob):
    vs = [ob.matrix_world @ v.co for v in ob.data.vertices]
    mn = Vector((min(v.x for v in vs), min(v.y for v in vs), min(v.z for v in vs)))
    mx = Vector((max(v.x for v in vs), max(v.y for v in vs), max(v.z for v in vs)))
    return mn, mx


def ground(ob):
    """bottom centre of the bounds -> origin"""
    mn, mx = bounds(ob)
    off = Vector((-(mn.x + mx.x) / 2, -(mn.y + mx.y) / 2, -mn.z))
    ob.data.transform(Matrix.Translation(off))
    return ob


def merge_records():
    os.makedirs(os.path.dirname(SRC_JSON), exist_ok=True)
    allr = {}
    for f in sorted(glob.glob(os.path.join(REC, "*.json"))):
        try:
            allr.update(json.load(open(f)))
        except Exception as e:
            print("REC skip", f, e)
    tmp = SRC_JSON + ".tmp.%d" % os.getpid()
    json.dump(allr, open(tmp, "w"), indent=1)
    os.replace(tmp, SRC_JSON)
    return allr


def finish(name, objs, source="procedural", licence="n/a (procedural)", author="", notes="", max_tex=None,
           uv=True, tri_budget=None, extra=None):
    """join objs (applying modifiers/transforms), UV (box-projected, only for meshes without UVs), ground, export,
    record. Returns the joined object."""
    for o in objs:
        if o and o.type == "MESH" and uv and not o.data.uv_layers:
            apply_mods(o); apply_tf(o)
            sc = 1.0
            if o.data.materials and o.data.materials[0] is not None:
                sc = o.data.materials[0].get("uv_scale", 1.0)
            uv_box(o, sc)
    ob = join(objs, "SM_Prop_" + name)
    # UV layer names must match for join; ensure a single layer named UVMap
    ground(ob)
    mn, mx = bounds(ob)
    size = [round(mx.x - mn.x, 3), round(mx.y - mn.y, 3), round(mx.z - mn.z, 3)]
    # drop unused material slots
    used = set(p.material_index for p in ob.data.polygons)
    for i in reversed(range(len(ob.data.materials))):
        if i not in used:
            ob.data.materials.pop(index=i)
            for p in ob.data.polygons:
                if p.material_index > i:
                    p.material_index -= 1
    mats = [m.name for m in ob.data.materials if m]
    for mn_ in mats:
        assert mn_.split("_")[0] in CLASSES, "material %s lacks a class token" % mn_
    assert len(mats) <= 6, "too many materials %s" % mats
    tris = tri_count(ob)
    small = max(size) < 1.0
    lim = max_tex or (1024 if small else 2048)
    for im in bpy.data.images:
        if im.users and im.size[0] > lim:
            h = max(1, int(lim * im.size[1] / im.size[0]))
            im.scale(lim, h)
    if tri_budget and tris > tri_budget:
        print("WARN %s tris %d > budget %d" % (name, tris, tri_budget))
    # remove everything else
    for o in list(bpy.data.objects):
        if o is not ob:
            bpy.data.objects.remove(o, do_unlink=True)
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, "SM_Prop_%s.glb" % name)
    bpy.ops.object.select_all(action="DESELECT")
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLB", use_selection=True, export_yup=True,
                              export_apply=True, export_image_format="JPEG", export_jpeg_quality=90,
                              export_draco_mesh_compression_enable=False, export_cameras=False,
                              export_lights=False, export_animations=False, export_skins=False,
                              export_morph=False)
    rec = {"glb": path, "size": size, "tris": tris, "materials": mats, "source": source, "licence": licence,
           "author": author, "notes": notes}
    if extra:
        rec.update(extra)
    os.makedirs(REC, exist_ok=True)
    tmp = os.path.join(REC, name + ".json.tmp")
    json.dump({name: rec}, open(tmp, "w"), indent=1)
    os.replace(tmp, os.path.join(REC, name + ".json"))
    merge_records()
    print("PROP %s size %s tris %d mats %s -> %s" % (name, size, tris, mats, path))
    return ob
