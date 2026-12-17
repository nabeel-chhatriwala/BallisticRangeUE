# W14 LAKE: architecture piece meshes for Campaign_Lake (boxes, walls with openings, cylinders), one GLB per mesh.
#   ~/tools/bin/blender -b --factory-startup --python lake_arch.py -- <structs.json> <out_dir>
# Box / wall: x 0..L, y -t/2..t/2, z 0..H (centred on y: a mirrored-Y import changes nothing); openings cut through y.
# Cylinder: bottom centre at the origin. UV0 = world scale (1 UV = 1 m, dominant-axis projection; cylinders unrolled).
# Closed manifold solids (exact boolean). Skips meshes whose spec is unchanged (out_dir/specs.json).
import bpy, bmesh, json, math, os, sys
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1:]
SPEC = json.load(open(argv[0]))["meshes"]
OUT = argv[1]
os.makedirs(OUT, exist_ok=True)
OLD = {}
if os.path.exists(os.path.join(OUT, "specs.json")):
    OLD = json.load(open(os.path.join(OUT, "specs.json")))


def reset():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o, do_unlink=True)
    for m in list(bpy.data.meshes):
        bpy.data.meshes.remove(m)


MAT = bpy.data.materials.get("Lake_Arch") or bpy.data.materials.new("Lake_Arch")


def obj_from_bm(bm, name):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me); bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def box_bm(x0, y0, z0, x1, y1, z1):
    bm = bmesh.new()
    r = bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:
        v.co = Vector((x0 if v.co.x < 0 else x1, y0 if v.co.y < 0 else y1, z0 if v.co.z < 0 else z1))
    return bm


def uv_box(ob):
    me = ob.data
    uv = me.uv_layers.new(name="UVMap") if not me.uv_layers else me.uv_layers[0]
    for poly in me.polygons:
        n = poly.normal
        ax = max(range(3), key=lambda i: abs(n[i]))
        for li in poly.loop_indices:
            co = me.vertices[me.loops[li].vertex_index].co
            if ax == 0:
                u, v = (co.y if n.x > 0 else -co.y), co.z
            elif ax == 1:
                u, v = (-co.x if n.y > 0 else co.x), co.z
            else:
                u, v = co.x, (co.y if n.z > 0 else -co.y)
            uv.data[li].uv = (u, v)


def uv_cyl(ob, r):
    me = ob.data
    uv = me.uv_layers.new(name="UVMap")
    for poly in me.polygons:
        n = poly.normal
        if abs(n.z) > 0.7:
            for li in poly.loop_indices:
                co = me.vertices[me.loops[li].vertex_index].co
                uv.data[li].uv = (co.x, co.y)
            continue
        angs = []
        for li in poly.loop_indices:
            co = me.vertices[me.loops[li].vertex_index].co
            angs.append(math.atan2(co.y, co.x))
        if max(angs) - min(angs) > math.pi:
            angs = [a + 2 * math.pi if a < 0 else a for a in angs]
        for li, a in zip(poly.loop_indices, angs):
            co = me.vertices[me.loops[li].vertex_index].co
            uv.data[li].uv = (a * r, co.z)


def finish(ob):
    ob.data.materials.clear(); ob.data.materials.append(MAT)
    for p in ob.data.polygons:
        p.use_smooth = False


def build_box(name, s):
    sx, sy, sz = s["size"]
    ob = obj_from_bm(box_bm(0.0, -sy / 2, 0.0, sx, sy / 2, sz), name)
    uv_box(ob); finish(ob)
    return ob


def build_wall(name, s):
    L, t, H = s["size"]
    ob = obj_from_bm(box_bm(0.0, -t / 2, 0.0, L, t / 2, H), name)
    for i, (hx0, hz0, hx1, hz1) in enumerate(s["holes"]):
        # openings touching an edge are extended past it so no sliver faces remain
        e = 0.05
        cx0 = hx0 - e if hx0 <= 1e-3 else hx0; cx1 = hx1 + e if hx1 >= L - 1e-3 else hx1
        cz0 = hz0 - e if hz0 <= 1e-3 else hz0; cz1 = hz1 + e if hz1 >= H - 1e-3 else hz1
        cut = obj_from_bm(box_bm(cx0, -t, cz0, cx1, t, cz1), name + "_cut%d" % i)
        mod = ob.modifiers.new("cut%d" % i, "BOOLEAN")
        mod.operation = "DIFFERENCE"; mod.solver = "EXACT"; mod.object = cut
        bpy.context.view_layer.objects.active = ob
        bpy.ops.object.modifier_apply(modifier=mod.name)
        bpy.data.objects.remove(cut, do_unlink=True)
    bm = bmesh.new(); bm.from_mesh(ob.data)
    bmesh.ops.dissolve_limit(bm, angle_limit=math.radians(1.0), verts=bm.verts, edges=bm.edges)
    bm.to_mesh(ob.data); bm.free()
    if ob.data.uv_layers:
        ob.data.uv_layers.remove(ob.data.uv_layers[0])
    uv_box(ob); finish(ob)
    return ob


def build_cyl(name, s):
    r, h, seg = s["r"], s["h"], s.get("seg", 12)
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, cap_tris=False, segments=seg, radius1=r, radius2=r, depth=h)
    bmesh.ops.translate(bm, vec=Vector((0, 0, h / 2)), verts=bm.verts)
    ob = obj_from_bm(bm, name)
    uv_cyl(ob, r); finish(ob)
    for p in ob.data.polygons:
        p.use_smooth = abs(p.normal.z) < 0.7
    return ob


def check_closed(ob):
    bm = bmesh.new(); bm.from_mesh(ob.data)
    bad = sum(1 for e in bm.edges if not e.is_manifold)
    bm.free()
    return bad == 0


built = 0; bad = []
for name, s in sorted(SPEC.items()):
    path = os.path.join(OUT, name + ".glb")
    if OLD.get(name) == s and os.path.exists(path):
        continue
    reset()
    ob = {"box": build_box, "wall": build_wall, "cyl": build_cyl}[s["kind"]](name, s)
    if not check_closed(ob):
        bad.append(name)
    bpy.ops.object.select_all(action="DESELECT")
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLB", use_selection=True, export_apply=True,
                              export_materials="EXPORT", export_yup=True)
    OLD[name] = s
    built += 1
json.dump(OLD, open(os.path.join(OUT, "specs.json"), "w"), indent=0)
print("LAKE_ARCH built %d of %d meshes; not closed: %s" % (built, len(SPEC), bad))
