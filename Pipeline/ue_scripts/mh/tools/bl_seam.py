# W9 MHGEN (Blender): neck-seam close-up of the BR torso top + a face mesh (UE cm JSON), 3 views.
#   blender -b --python bl_seam.py -- <out.png> <torso_top.json> <face.json> [n_head_verts]
import bpy, json, math, sys
import numpy as np
from mathutils import Vector

a = sys.argv[sys.argv.index("--") + 1:]
OUTP, TOR, FACE = a[0], a[1], a[2]
NH = int(a[3]) if len(a) > 3 else 0
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene


def mat(name, col):
    m = bpy.data.materials.new(name); m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]; b.inputs["Base Color"].default_value = col + (1,); b.inputs["Roughness"].default_value = 0.6
    return m


def mk(name, V, T, m):
    P = np.stack([V[:, 0], -V[:, 1], V[:, 2]], 1) / 100.0
    me = bpy.data.meshes.new(name); me.from_pydata(P.tolist(), [], T[:, [0, 2, 1]].tolist()); me.update()
    for p in me.polygons: p.use_smooth = True
    o = bpy.data.objects.new(name, me); sc.collection.objects.link(o); o.data.materials.append(m)
    return o


t = json.load(open(TOR)); TV = np.array(t["verts"]); TT = np.array(t["tris"]); TM = np.array(t["mat"])
mk("torso_skin", TV, TT[TM == "skin"], mat("skin", (0.62, 0.52, 0.47)))
mk("torso_cloth", TV, TT[TM != "skin"], mat("cloth", (0.25, 0.27, 0.32)))
f = json.load(open(FACE)); FV = np.array(f["verts"]); FT = np.array(f["tris"]).reshape(-1, 3)
if NH:
    FT = FT[np.all(FT < NH, axis=1)]
mk("face", FV, FT, mat("face", (0.45, 0.55, 0.70)))
neck = Vector((0.0, -0.04, 1.63))
for nm, loc, e in (("k", (1.2, -2.0, 2.4), 70), ("f", (-1.6, -1.6, 1.8), 25), ("r", (0, 2.0, 2.2), 30)):
    ld = bpy.data.lights.new(nm, "AREA"); ld.energy = e; ld.size = 2.0
    lo = bpy.data.objects.new(nm, ld); lo.location = loc; sc.collection.objects.link(lo)
    lo.rotation_euler = (neck - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
w = bpy.data.worlds.new("w"); sc.world = w; w.use_nodes = True; w.node_tree.nodes["Background"].inputs["Color"].default_value = (0.2, 0.21, 0.23, 1)
sc.view_settings.view_transform = "Standard"
sc.render.resolution_x = 720; sc.render.resolution_y = 720
cam_d = bpy.data.cameras.new("c"); cam_d.lens = 85
cam = bpy.data.objects.new("c", cam_d); sc.collection.objects.link(cam); sc.camera = cam
fz = float(np.mean(FV[:, 2])) / 100.0
import os
base = os.path.splitext(OUTP)[0]
outs = []
for i, yaw in enumerate([0, 40, 90]):
    r = 0.62
    tgt = Vector((0.0, -0.03, fz - 0.07))
    cam.location = tgt + Vector((r * math.sin(math.radians(yaw)), -r * math.cos(math.radians(yaw)), 0.02))
    cam.rotation_euler = (tgt - cam.location).to_track_quat("-Z", "Y").to_euler()
    sc.render.filepath = "%s_%d.png" % (base, i)
    bpy.ops.render.render(write_still=True)
    outs.append(sc.render.filepath)
print("BRMH seam", outs)
