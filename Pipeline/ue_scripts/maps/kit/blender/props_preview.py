# W14 KIT props: Cycles preview of prop GLBs (3/4 front view from -y/+x, sky world + sun, ground plane, 1.75 m grey
# reference figure at -x for scale).
#   blender -b --factory-startup --python props_preview.py -- <out_dir> <res> <glb> [<glb> ...]
import bpy, math, os, sys
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1:]
OUT, RES, FILES = argv[0], int(argv[1]), argv[2:]
os.makedirs(OUT, exist_ok=True)
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o, do_unlink=True)
sc = bpy.context.scene
sc.render.engine = "CYCLES"
sc.cycles.device = "CPU"
sc.cycles.samples = 32
sc.cycles.use_denoising = True
sc.render.resolution_x = RES
sc.render.resolution_y = int(RES * 0.75)
sc.view_settings.view_transform = "AgX"
w = bpy.data.worlds.new("w"); sc.world = w
try:
    w.use_nodes = True
except Exception:
    pass
nt = w.node_tree
bg = nt.nodes.get("Background")
bg.inputs["Color"].default_value = (0.55, 0.66, 0.85, 1)
bg.inputs["Strength"].default_value = 0.8
sun = bpy.data.lights.new("sun", "SUN"); sun.energy = 3.0; sun.angle = math.radians(1.5)
so = bpy.data.objects.new("sun", sun); sc.collection.objects.link(so)
so.rotation_euler = (math.radians(50), 0, math.radians(-30))
cam = bpy.data.cameras.new("cam"); cam.lens = 50
co = bpy.data.objects.new("cam", cam); sc.collection.objects.link(co); sc.camera = co
gm = bpy.data.materials.new("ground"); gm.use_nodes = True
gm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.32, 0.31, 0.3, 1)
gm.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.9
bpy.ops.mesh.primitive_plane_add(size=200)
gp = bpy.context.active_object; gp.data.materials.append(gm)
fm = bpy.data.materials.new("fig"); fm.use_nodes = True
fm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.55, 0.55, 0.58, 1)
bpy.ops.mesh.primitive_cylinder_add(radius=0.18, depth=1.45, location=(0, 0, 0.725))
fig = bpy.context.active_object; fig.data.materials.append(fm)
bpy.ops.mesh.primitive_uv_sphere_add(radius=0.12, location=(0, 0, 1.6))
head = bpy.context.active_object; head.data.materials.append(fm)

for f in FILES:
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=f)
    new = [o for o in bpy.data.objects if o not in before]
    meshes = [o for o in new if o.type == "MESH"]
    if not meshes:
        continue
    mn = Vector((1e9, 1e9, 1e9)); mx = Vector((-1e9, -1e9, -1e9))
    for o in meshes:
        for v in o.bound_box:
            p = o.matrix_world @ Vector(v)
            mn = Vector(map(min, mn, p)); mx = Vector(map(max, mx, p))
    # reference figure left of the prop (at -x), on the front line
    fx = mn.x - 0.6
    fig.location = (fx, mn.y - 0.2, 0.725); head.location = (fx, mn.y - 0.2, 1.6)
    mn2 = Vector((min(mn.x, fx - 0.2), min(mn.y, mn.y - 0.4), 0)); mx2 = Vector((mx.x, mx.y, max(mx.z, 1.75)))
    c = (mn2 + mx2) / 2; r = (mx2 - mn2).length / 2
    d = Vector({"front": (1.0, -0.45, 0.3), "rear": (-1.0, 0.45, 0.3), "top": (0.3, -0.5, 1.2), "side": (0.0, -1.0, 0.12),
                "back": (-1.0, 0.0, 0.22), "nose": (1.0, 0.0, 0.22)}.get(
        os.environ.get("PREVIEW_VIEW", ""), (0.55, -1.0, 0.38))).normalized()
    vf = 2 * math.atan(18.0 * sc.render.resolution_y / sc.render.resolution_x / cam.lens)
    co.location = c + d * (r / math.sin(vf / 2)) * 1.02 * float(os.environ.get("PREVIEW_ZOOM", "1"))
    co.rotation_euler = (c - co.location).to_track_quat("-Z", "Y").to_euler()
    cam.clip_end = 1000
    sc.render.filepath = os.path.join(OUT, os.path.basename(f).replace(".glb", (("_" + os.environ["PREVIEW_VIEW"]) if os.environ.get("PREVIEW_VIEW") else "") + ".png"))
    bpy.ops.render.render(write_still=True)
    for o in new:
        bpy.data.objects.remove(o, do_unlink=True)
    print("PREVIEW", sc.render.filepath, "bounds", tuple(round(x, 2) for x in (mx - mn)))
