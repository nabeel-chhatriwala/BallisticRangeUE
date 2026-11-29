# W9 MHGEN (Blender headless): clay renders of meshes given as JSON {verts (UE cm), tris} side by side, front + 3/4 views.
#   blender -b --python bl_clay.py -- <out.png> <mesh.json[:xf.npy][:firstN][:label]> ...
# xf.npy = [s, R(9), t] similarity applied to the verts (UE frame) before rendering.
import bpy, json, math, sys, os
import numpy as np
from mathutils import Vector

a = sys.argv[sys.argv.index("--") + 1:]
OUTP = a[0]
items = a[1:]
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
clay = bpy.data.materials.new("clay"); clay.use_nodes = True
b = clay.node_tree.nodes["Principled BSDF"]; b.inputs["Base Color"].default_value = (0.62, 0.55, 0.5, 1); b.inputs["Roughness"].default_value = 0.6
objs = []
for k, it in enumerate(items):
    parts = it.split(":")
    d = json.load(open(parts[0]))
    V = np.array(d["verts"], dtype=float)
    T = np.array(d["tris"], dtype=int).reshape(-1, 3)
    n = int(parts[2]) if len(parts) > 2 and parts[2] else len(V)
    if n < len(V):
        keep = np.all(T < n, axis=1); T = T[keep]; V = V[:n]
    if len(parts) > 1 and parts[1]:
        x = np.load(parts[1]); s, R, t = x[0], x[1:10].reshape(3, 3), x[10:13]
        V = (s * (R @ V.T)).T + t
    # UE cm -> Blender m (y flip), and winding flip back
    P = np.stack([V[:, 0], -V[:, 1], V[:, 2]], 1) / 100.0
    me = bpy.data.meshes.new("m%d" % k)
    me.from_pydata(P.tolist(), [], T[:, [0, 2, 1]].tolist())
    me.update()
    for p in me.polygons: p.use_smooth = True
    o = bpy.data.objects.new("o%d" % k, me); sc.collection.objects.link(o); o.data.materials.append(clay)
    objs.append((o, parts[3] if len(parts) > 3 else os.path.basename(parts[0])))
# arrange: each object in a column, two rows (front, 3/4); use instances shifted in x
ref_z = None
cols = []
for i, (o, lab) in enumerate(objs):
    vs = [o.matrix_world @ v.co for v in o.data.vertices]
    zmax = max(v.z for v in vs); cx = sum(v.x for v in vs) / len(vs); cy = sum(v.y for v in vs) / len(vs)
    o.location = Vector((i * 0.32 - cx, -cy, 1.80 - zmax))
    o2 = o.copy(); o2.data = o.data; sc.collection.objects.link(o2)
    o2.location = Vector((0, 0, 0)); o2.rotation_euler = (0, 0, math.radians(-35))
    bpy.context.view_layer.update()
    vs2 = [o2.matrix_world @ v.co for v in o2.data.vertices]
    cx2 = sum(v.x for v in vs2) / len(vs2); cy2 = sum(v.y for v in vs2) / len(vs2)
    o2.location = Vector((i * 0.32 - cx2, -cy2, 1.80 - zmax - 0.34))
W = len(objs) * 0.32
cam_d = bpy.data.cameras.new("c"); cam_d.type = "ORTHO"; cam_d.ortho_scale = max(W, 0.70) * 1.02
cam = bpy.data.objects.new("c", cam_d); sc.collection.objects.link(cam)
cam.location = Vector(((len(objs) - 1) * 0.16, -2.0, 1.80 - 0.30)); cam.rotation_euler = (math.radians(90), 0, 0); sc.camera = cam
for nm, loc, e in (("k", (1.5, -2.5, 3.0), 160), ("f", (-2.0, -2.0, 2.0), 50), ("r", (0, 2.0, 2.5), 60)):
    ld = bpy.data.lights.new(nm, "AREA"); ld.energy = e; ld.size = 2.0
    lo = bpy.data.objects.new(nm, ld); lo.location = loc; sc.collection.objects.link(lo)
    lo.rotation_euler = (Vector((0.5, 0, 1.5)) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
w = bpy.data.worlds.new("w"); sc.world = w; w.use_nodes = True; w.node_tree.nodes["Background"].inputs["Color"].default_value = (0.2, 0.21, 0.23, 1)
sc.render.engine = "BLENDER_EEVEE" if "BLENDER_EEVEE" in [e.identifier for e in bpy.types.RenderSettings.bl_rna.properties["engine"].enum_items] else "CYCLES"
if sc.render.engine == "CYCLES":
    sc.cycles.samples = 24
sc.view_settings.view_transform = "Standard"
sc.render.resolution_x = int(420 * len(objs)); sc.render.resolution_y = int(420 * 0.70 / max(W, 0.70) * len(objs) / len(objs) * 2.2)
sc.render.resolution_y = int(sc.render.resolution_x * 0.70 / (max(W, 0.70) * 1.02) * 1.0)
sc.render.filepath = OUTP
bpy.ops.render.render(write_still=True)
print("BRMH clay", OUTP, [l for _, l in objs])
