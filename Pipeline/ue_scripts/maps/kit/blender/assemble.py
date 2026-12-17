# W14 KIT QA: assemble whole buildings in Blender from the layout pieces + generated GLBs (same transform maths as kit.py),
# render Cycles stills. Catches gaps / overlaps / flipped pieces before UE.
#   python3 -P dump_pieces.py <spec json> > pieces.json ; blender -b --factory-startup --python assemble.py -- pieces.json <glb_dir> <out.png> [view]
import bpy, json, math, os, sys
from mathutils import Matrix, Vector
argv = sys.argv[sys.argv.index("--") + 1:]
P = json.load(open(argv[0]))
GLB = argv[1]
OUT = argv[2]
VIEW = argv[3] if len(argv) > 3 else "front"
mods = json.load(open(os.path.join(GLB, "modules_out.json")))
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o, do_unlink=True)
COL = {"Render": (0.78, 0.62, 0.38), "Rustic": (0.75, 0.72, 0.66), "Inner": (0.5, 0.5, 0.5), "Stone": (0.85, 0.82, 0.74),
       "Frame": (0.9, 0.9, 0.88), "Metal": (0.15, 0.15, 0.16), "Slate": (0.22, 0.24, 0.28), "RoofTile": (0.55, 0.22, 0.12),
       "Copper": (0.3, 0.55, 0.45), "Brick": (0.5, 0.22, 0.15), "Glass": (0.05, 0.07, 0.1), "Precast": (0.66, 0.65, 0.62),
       "Panel": (0.4, 0.42, 0.45), "ClockFace": (0.95, 0.93, 0.85), "Concrete": (0.6, 0.6, 0.58), "Shutter": (0.25, 0.4, 0.28),
       "Door": (0.3, 0.18, 0.1), "Roller": (0.6, 0.6, 0.6), "Sign": (0.1, 0.1, 0.1), "RoofDeck": (0.4, 0.4, 0.4), "Paving": (0.6, 0.58, 0.55)}
SWAP = Matrix(((1, 0, 0, 0), (0, -1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)))   # undo kitgen's pre-mirror (y -> -y)
cache = {}


def load(path):
    if path in cache:
        return cache[path]
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=path)
    new = [o for o in bpy.data.objects if o not in before and o.type == "MESH"]
    ob = new[0]
    for m in ob.data.materials:
        if m is None:
            continue
        b = m.name.split(".")[0]
        m.use_nodes = True
        bs = m.node_tree.nodes.get("Principled BSDF")
        if bs:
            c = COL.get(b, (0.9, 0.1, 0.9))
            bs.inputs["Base Color"].default_value = (c[0], c[1], c[2], 1)
            bs.inputs["Roughness"].default_value = 0.6
    ob.hide_render = True
    ob.hide_viewport = True
    cache[path] = ob
    return ob


def place(src, M):
    o = bpy.data.objects.new(src.name + "_i", src.data)
    bpy.context.scene.collection.objects.link(o)
    o.matrix_world = M
    return o


def frame(o, ex, ey, ez, sc):
    return Matrix(((ex[0] * sc[0], ey[0] * sc[1], ez[0] * sc[2], o[0]), (ex[1] * sc[0], ey[1] * sc[1], ez[1] * sc[2], o[1]),
                   (ex[2] * sc[0], ey[2] * sc[1], ez[2] * sc[2], o[2]), (0, 0, 0, 1)))


n = 0
for p in P:
    e = mods["modules"].get(p["module"])
    if e is None:
        continue
    src = load(e["file"])
    sz = e["size"]
    sc = [p["size"][i] / sz[i] if sz[i] > 1e-6 else 1 for i in range(3)]
    if abs(p["size"][1] - sz[1]) < 0.05:
        sc[1] = 1.0
    M = frame(p["o"], p["ex"], p["ey"], p["ez"], sc) @ SWAP
    place(src, M)
    n += 1
    for c in e.get("children", []):
        if c.get("optional") == "shutters" and not P_SHUT if False else False:
            pass
        ce = mods["children"].get(c["mesh"])
        if ce is None:
            continue
        csrc = load(ce["file"])
        ms = ce["size"]
        o = [c["o"][i] * sc[i] for i in range(3)]
        s2 = [c["size"][i] * sc[i] for i in range(3)]
        ex, ey, ez = p["ex"], p["ey"], p["ez"]
        if c.get("plane") == "xy":
            gx, gz, gy = ex, ey, [-ez[0], -ez[1], -ez[2]]
            o[2] += s2[2]
            cs = [s2[0] / ms[0], s2[2] / ms[1], s2[1] / ms[2]]
        else:
            gx, gy, gz = ex, ey, ez
            cs = [s2[i] / ms[i] for i in range(3)]
        pl = [p["o"][k] + ex[k] * o[0] + ey[k] * o[1] + ez[k] * o[2] for k in range(3)]
        place(csrc, frame(pl, gx, gy, gz, cs) @ SWAP)
# scene
sc_ = bpy.context.scene
sc_.render.engine = "CYCLES"; sc_.cycles.device = "CPU"; sc_.cycles.samples = 32; sc_.cycles.use_denoising = True
sc_.render.resolution_x = 1400; sc_.render.resolution_y = 900
w = bpy.data.worlds.new("w"); sc_.world = w; w.use_nodes = True
w.node_tree.nodes["Background"].inputs[0].default_value = (0.55, 0.65, 0.8, 1)
w.node_tree.nodes["Background"].inputs[1].default_value = 0.7
sun = bpy.data.lights.new("sun", "SUN"); sun.energy = 4.0
so = bpy.data.objects.new("sun", sun); sc_.collection.objects.link(so); so.rotation_euler = (math.radians(55), 0, math.radians(-30))
bpy.ops.mesh.primitive_plane_add(size=400, location=(0, 0, 0))
mn = Vector((1e9,) * 3); mx = Vector((-1e9,) * 3)
for o in sc_.objects:
    if o.type == "MESH" and not o.hide_render and o.name != "Plane":
        for v in o.bound_box:
            wv = o.matrix_world @ Vector(v)
            mn = Vector(map(min, mn, wv)); mx = Vector(map(max, mx, wv))
c = (mn + mx) / 2; r = (mx - mn).length / 2
cam = bpy.data.cameras.new("cam"); cam.lens = 35
co = bpy.data.objects.new("cam", cam); sc_.collection.objects.link(co); sc_.camera = co
d = {"front": Vector((0.35, -1.0, 0.35)), "back": Vector((-0.35, 1.0, 0.45)), "top": Vector((0.3, -0.6, 1.2)),
     "side": Vector((-1.0, -0.4, 0.3))}[VIEW].normalized()
co.location = c + d * r * 2.1
co.rotation_euler = (c - co.location).to_track_quat("-Z", "Y").to_euler()
sc_.render.filepath = OUT
bpy.ops.render.render(write_still=True)
print("ASSEMBLE %d pieces -> %s" % (n, OUT))
