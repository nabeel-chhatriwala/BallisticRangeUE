# LOOK: Cycles preview of the head from a saved BRH blend (cm units): blender -b --python hair_preview.py -- <blend> <out.png> [tint r g b]
import bpy, sys, math
from mathutils import Vector
a = sys.argv[sys.argv.index("--") + 1:]
bpy.ops.wm.open_mainfile(filepath=a[0])
ob = [o for o in bpy.data.objects if o.type == "MESH" and o.name.startswith("BRH_") and len(o.data.polygons) > 20000][0]
tint = [float(x) for x in a[3:6]] if len(a) >= 6 else [0.3, 0.2, 0.12]
img = bpy.data.images.load("/mnt/c/Users/confido_employee/ue_assets_human2/tex/T_BRH2_HairCards_D.png")
for i, m in enumerate(ob.data.materials):
    m.use_nodes = True
    nt = m.node_tree; nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial"); bs = nt.nodes.new("ShaderNodeBsdfPrincipled"); nt.links.new(bs.outputs[0], out.inputs[0])
    if m.name.startswith("hair"):
        t = nt.nodes.new("ShaderNodeTexImage"); t.image = img
        uv = nt.nodes.new("ShaderNodeUVMap"); uv.uv_map = "UVTex"; nt.links.new(uv.outputs[0], t.inputs[0])
        mix = nt.nodes.new("ShaderNodeMix"); mix.data_type = "RGBA"; mix.blend_type = "MULTIPLY"; mix.inputs[0].default_value = 1.0
        nt.links.new(t.outputs[0], mix.inputs[6]); mix.inputs[7].default_value = (tint[0] * 2, tint[1] * 2, tint[2] * 2, 1)
        nt.links.new(mix.outputs[2], bs.inputs["Base Color"]); nt.links.new(t.outputs[1], bs.inputs["Alpha"]); bs.inputs["Roughness"].default_value = 0.4
        m.blend_method = "HASHED" if hasattr(m, "blend_method") else None
    else:
        bs.inputs["Base Color"].default_value = (0.55, 0.38, 0.3, 1) if m.name == "skin" else (0.5, 0.5, 0.5, 1)
sc = bpy.context.scene
sc.render.image_settings.file_format = "PNG"; sc.render.engine = "CYCLES"; sc.cycles.samples = 24; sc.cycles.device = "CPU"
sc.render.resolution_x = 900; sc.render.resolution_y = 700
head = max(((ob.matrix_world @ v.co).z for v in ob.data.vertices)); U = head / 1.85
print('HEADZ', head, U)
cam = bpy.data.objects.new("c", bpy.data.cameras.new("c")); sc.collection.objects.link(cam); sc.camera = cam
cam.data.lens = 85; cam.data.clip_start = 0.01 * U; cam.data.clip_end = 100 * U
for name, loc, tgt in (("front", (0, -0.9 * U, head - 0.12 * U), (0, 0, head - 0.12 * U)), ("side", (0.9 * U, 0, head - 0.12 * U), (0, 0, head - 0.12 * U)), ("back", (0, 0.9 * U, head - 0.12 * U), (0, 0, head - 0.12 * U))):
    cam.location = Vector(loc); d = Vector(tgt) - cam.location
    cam.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()
    sun = bpy.data.objects.get("sun") or bpy.data.objects.new("sun", bpy.data.lights.new("sun", "SUN"))
    if sun.name not in sc.collection.objects: sc.collection.objects.link(sun)
    sun.data.energy = 4; sun.rotation_euler = (math.radians(50), 0, math.radians(30 if name != "back" else 200))
    bpy.data.worlds.new("w") if not sc.world else None
    sc.world = sc.world or bpy.data.worlds["w"]; sc.world.use_nodes = True; sc.world.node_tree.nodes["Background"].inputs[1].default_value = 0.6
    sc.render.filepath = a[1].replace(".png", "_%s.png" % name); bpy.ops.render.render(write_still=True)
