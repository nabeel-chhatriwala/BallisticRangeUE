# W8 FACE: clay preview of the face.json expression presets on a rebuilt head (Blender Cycles, CPU) to tune them before UE.
#   br-blender -b --python preview_expr.py -- <head.fbx> <face.json> <out dir> [expr ...]
import sys, os, json, math, bpy
from mathutils import Vector
a = sys.argv[sys.argv.index("--") + 1:]
fbx, cfgp, out = a[0], a[1], a[2]
exprs = a[3:] or ["neutral", "fear", "pain", "shock", "plead", "dead"]
os.makedirs(out, exist_ok=True)
cfg = json.load(open(cfgp))
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
bpy.ops.import_scene.fbx(filepath=fbx)
head = [o for o in bpy.data.objects if o.type == "MESH"][0]
for o in bpy.data.objects:
    if o.type == "ARMATURE":
        o.hide_render = True
me = head.data
# clay + dark eyes / hair so the eyelids read
mats = {}
def mat(name, col, rough=0.5):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = col
    b.inputs["Roughness"].default_value = rough
    return m
clay = mat("clay", (0.72, 0.6, 0.53, 1), 0.55)
dark = mat("dark", (0.05, 0.04, 0.035, 1), 0.4)
eye = mat("eye", (0.85, 0.85, 0.83, 1), 0.15)
for i, s in enumerate(me.materials):
    n = s.name.split(".")[0]
    me.materials[i] = {"eyes": eye, "eyebrows": dark, "eyelashes": dark, "hair": dark, "teeth": eye, "tongue": clay}.get(n, clay)
# bounding box of the face (eyes)
co = [head.matrix_world @ v.co for v in me.vertices]
zs = sorted(c.z for c in co)
top = zs[-1]
eyes = [head.matrix_world @ me.vertices[l].co for p in me.polygons if me.materials[p.material_index] == eye for l in p.vertices]
ec = sum(eyes, Vector()) / max(1, len(eyes))
sc = bpy.context.scene
sc.render.engine = "CYCLES"
sc.cycles.device = "CPU"
sc.cycles.samples = 24
sc.cycles.use_denoising = True
sc.render.resolution_x = 480; sc.render.resolution_y = 560
cam_d = bpy.data.cameras.new("cam"); cam_d.lens = 85
cam = bpy.data.objects.new("cam", cam_d); sc.collection.objects.link(cam); sc.camera = cam
# FBX import: forward of the face = -Y in Blender (after axis conversion the mesh faces -Y? detect from the eyes vs head centre)
cen = sum(co, Vector()) / len(co)
fwd = (ec - cen); fwd.z = 0; fwd.normalize()
tgt = ec + Vector((0, 0, -0.04 * (top - zs[0])))
cam.location = tgt + fwd * (top - zs[0]) * 2.3 + Vector((0, 0, 0.1 * (top - zs[0])))
d = tgt - cam.location
cam.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()
for nm, e, loc in (("key", 900, fwd * 2 + Vector((1.2, 0, 1.5))), ("fill", 300, fwd * 2 + Vector((-1.5, 0, 0.3)))):
    l = bpy.data.lights.new(nm, "AREA"); l.energy = e * ((top - zs[0]) / 30.0) ** 2; l.size = 1.0 * (top - zs[0]) / 30.0
    lo = bpy.data.objects.new(nm, l); sc.collection.objects.link(lo); lo.location = tgt + loc * (top - zs[0]) / 1.0 * 0.5
    lo.rotation_euler = (tgt - lo.location).to_track_quat("-Z", "Y").to_euler()
sc.world = bpy.data.worlds.new("w"); sc.world.use_nodes = True
sc.world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.25, 0.27, 0.3, 1)
kb = me.shape_keys.key_blocks if me.shape_keys else {}
E = cfg["expressions"]
for ex in exprs:
    for k in (list(kb)[1:] if me.shape_keys else []):
        k.value = 0.0
    w = {}
    if ex == "plead":
        for k, v in E["fear"].items():
            if not k.startswith("_"):
                w[k] = v * 0.75
        for k, v in E["plead"].items():
            if not k.startswith("_"):
                w[k] = 1 - (1 - w.get(k, 0)) * (1 - v)
    elif ex in E:
        w = {k: v for k, v in E[ex].items() if not k.startswith("_")}
    elif "=" in ex:
        w = {kv.split("=")[0]: float(kv.split("=")[1]) for kv in ex.split(",")}
    elif ex.startswith("viseme_") or ex in kb:
        w = {ex: 1.0}
    for k, v in w.items():
        if k in kb:
            kb[k].value = v
    sc.render.filepath = os.path.join(out, "%s.png" % ex.replace("=", "_").replace(",", "__"))
    bpy.ops.render.render(write_still=True)
    print("PREVIEW", ex, sc.render.filepath)
