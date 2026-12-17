# W14 KIT props: list objects / materials / bounds of a downloaded vehicle GLB.
#   blender -b --factory-startup --python props_veh_inspect.py -- <glb>
import bpy, sys
from mathutils import Vector
src = sys.argv[sys.argv.index("--") + 1]
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o, do_unlink=True)
bpy.ops.import_scene.gltf(filepath=src)
bpy.context.view_layer.update()
mn = Vector((1e9,) * 3); mx = Vector((-1e9,) * 3)
tot = 0
mats = {}
for o in bpy.data.objects:
    if o.type != "MESH":
        print("NONMESH", o.type, o.name)
        continue
    tris = sum(len(p.vertices) - 2 for p in o.data.polygons)
    tot += tris
    omn = Vector((1e9,) * 3); omx = Vector((-1e9,) * 3)
    for v in o.bound_box:
        p = o.matrix_world @ Vector(v)
        omn = Vector(map(min, omn, p)); omx = Vector(map(max, omx, p))
    mn = Vector(map(min, mn, omn)); mx = Vector(map(max, mx, omx))
    ms = [m.name if m else None for m in o.data.materials]
    for p in o.data.polygons:
        if p.material_index < len(ms) and ms[p.material_index]:
            mats[ms[p.material_index]] = mats.get(ms[p.material_index], 0) + 1
    print("OBJ %-40s tris %7d  min %s max %s mats %s" % (o.name[:40], tris, tuple(round(x, 2) for x in omn), tuple(round(x, 2) for x in omx), ms))
print("TOTAL tris", tot, "bounds", tuple(round(x, 3) for x in mn), tuple(round(x, 3) for x in mx))
for m in bpy.data.materials:
    if not m.node_tree:
        continue
    b = next((n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None)
    imgs = [n.image.name + "%s" % (tuple(n.image.size),) for n in m.node_tree.nodes if n.type == "TEX_IMAGE" and n.image]
    if b:
        c = b.inputs["Base Color"].default_value
        print("MAT %-35s faces %7d col (%.2f %.2f %.2f) rough %.2f metal %.2f alpha %.2f trans %.2f emis %s imgs %s" % (
            m.name[:35], mats.get(m.name, 0), c[0], c[1], c[2], b.inputs["Roughness"].default_value, b.inputs["Metallic"].default_value,
            b.inputs["Alpha"].default_value, b.inputs["Transmission Weight"].default_value,
            tuple(round(x, 2) for x in b.inputs["Emission Color"].default_value[:3]) if b.inputs["Emission Strength"].default_value > 0 else None, imgs))
    else:
        print("MAT %-35s faces %7d (no principled) nodes %s" % (m.name, mats.get(m.name, 0), [n.type for n in m.node_tree.nodes]))
