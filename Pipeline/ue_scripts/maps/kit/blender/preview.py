# W14 KIT: Cycles preview stills of generated module GLBs (geometry QA).
#   blender -b --factory-startup --python preview.py -- <glb_dir> <out_dir> [filter_substring] [res]
import bpy, math, os, sys
from mathutils import Vector
argv = sys.argv[sys.argv.index("--") + 1:]
SRC, OUT = argv[0], argv[1]
FLT = argv[2] if len(argv) > 2 else ""
RES = int(argv[3]) if len(argv) > 3 else 360
os.makedirs(OUT, exist_ok=True)
COL = {"Render": (0.78, 0.62, 0.38), "Rustic": (0.75, 0.72, 0.66), "Inner": (0.5, 0.5, 0.5), "Stone": (0.82, 0.78, 0.7),
       "Frame": (0.15, 0.2, 0.18), "Metal": (0.25, 0.25, 0.27), "Slate": (0.2, 0.22, 0.26), "RoofTile": (0.55, 0.25, 0.15),
       "Copper": (0.3, 0.55, 0.45), "Brick": (0.5, 0.22, 0.15), "Glass": (0.1, 0.15, 0.2), "Precast": (0.66, 0.65, 0.62),
       "Panel": (0.4, 0.42, 0.45), "ClockFace": (0.95, 0.93, 0.85), "Concrete": (0.6, 0.6, 0.58), "Shutter": (0.3, 0.42, 0.3),
       "Door": (0.3, 0.18, 0.1), "Roller": (0.6, 0.6, 0.6), "Sign": (0.1, 0.1, 0.1)}


def setup():
    sc = bpy.context.scene
    sc.render.engine = "CYCLES"
    sc.cycles.device = "CPU"
    sc.cycles.samples = 24
    sc.cycles.use_denoising = True
    sc.render.resolution_x = RES
    sc.render.resolution_y = int(RES * 0.8)
    w = bpy.data.worlds.new("w"); sc.world = w; w.use_nodes = True
    w.node_tree.nodes["Background"].inputs[0].default_value = (0.55, 0.65, 0.8, 1)
    w.node_tree.nodes["Background"].inputs[1].default_value = 0.6
    sun = bpy.data.lights.new("sun", "SUN"); sun.energy = 4.0; sun.angle = 0.05
    so = bpy.data.objects.new("sun", sun); sc.collection.objects.link(so)
    so.rotation_euler = (math.radians(50), 0, math.radians(-35))
    cam = bpy.data.cameras.new("cam"); cam.lens = 35
    co = bpy.data.objects.new("cam", cam); sc.collection.objects.link(co); sc.camera = co
    return co


def main():
    cam = setup()
    files = sorted(f for f in os.listdir(SRC) if f.endswith(".glb") and FLT in f)
    for f in files:
        before = set(bpy.data.objects)
        bpy.ops.import_scene.gltf(filepath=os.path.join(SRC, f))
        new = [o for o in bpy.data.objects if o not in before and o.type == "MESH"]
        if not new:
            continue
        for o in new:
            for m in o.data.materials:
                if m is None:
                    continue
                base = m.name.split(".")[0]
                m.use_nodes = True
                bsdf = m.node_tree.nodes.get("Principled BSDF")
                if bsdf:
                    c = COL.get(base, (0.8, 0.2, 0.8))
                    bsdf.inputs["Base Color"].default_value = (c[0], c[1], c[2], 1)
                    bsdf.inputs["Roughness"].default_value = 0.6
        mn = Vector((1e9, 1e9, 1e9)); mx = Vector((-1e9, -1e9, -1e9))
        for o in new:
            for v in o.bound_box:
                w = o.matrix_world @ Vector(v)
                mn = Vector(map(min, mn, w)); mx = Vector(map(max, mx, w))
        c = (mn + mx) / 2; r = (mx - mn).length / 2
        # Blender frame after glTF import: our module +x -> +x, module +y (into the building) -> +y, z up.
        d = Vector((0.55, -1.0, 0.45)).normalized()
        cam.location = c + d * r * 2.6
        cam.rotation_euler = (c - cam.location).to_track_quat("-Z", "Y").to_euler()
        bpy.context.scene.render.filepath = os.path.join(OUT, f.replace(".glb", ".png"))
        bpy.ops.render.render(write_still=True)
        for o in new:
            bpy.data.objects.remove(o, do_unlink=True)
        print("PREVIEW", f)


main()
