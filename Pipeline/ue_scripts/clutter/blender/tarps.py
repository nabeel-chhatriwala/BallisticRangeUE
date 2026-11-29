"""CLUTTER: draped poly tarps (cloth-simulated) + a broken cinder block set -> ue_assets_clutter/glb/*.glb
run: ~/tools/bin/br-blender -b --python /mnt/c/Users/confido_employee/ue_scripts/clutter/blender/tarps.py"""
import bpy, bmesh, math, random, os
import numpy as np
OUT = '/mnt/c/Users/confido_employee/ue_assets_clutter/glb'
TEX = OUT + '/tex'
os.makedirs(TEX, exist_ok=True)
rng = np.random.default_rng(5)


def fbm(n, scale, oct=5, seed=0):
    r = np.random.default_rng(seed); out = np.zeros((n, n)); amp = 1; tot = 0
    for o in range(oct):
        s = int(scale * 2 ** o) + 1; g = r.random((s + 1, s + 1))
        xs = np.linspace(0, s, n); i0 = np.floor(xs).astype(int).clip(0, s - 1); f = xs - i0; f = f * f * (3 - 2 * f)
        a = g[i0][:, i0] * (1 - f)[None, :] + g[i0][:, i0 + 1] * f[None, :]
        b = g[i0 + 1][:, i0] * (1 - f)[None, :] + g[i0 + 1][:, i0 + 1] * f[None, :]
        out += (a * (1 - f)[:, None] + b * f[:, None]) * amp; tot += amp; amp *= 0.5
    return out / tot


def save_img(name, rgb):
    n = rgb.shape[0]
    img = bpy.data.images.new(name, n, n, alpha=False)
    px = np.ones((n, n, 4), np.float32); px[..., :3] = np.clip(rgb, 0, 1)
    img.pixels.foreach_set(px[::-1].ravel())
    img.filepath_raw = f'{TEX}/{name}.png'; img.file_format = 'PNG'; img.save()
    return img


def tarp_textures(name, col):
    n = 1024
    yy, xx = np.mgrid[0:n, 0:n] / n
    weave = 0.93 + 0.07 * ((np.sin(xx * n * 0.9) > 0) ^ (np.sin(yy * n * 0.9) > 0))
    fade = 0.8 + 0.35 * fbm(n, 3, 4, 1)
    dirt = fbm(n, 6, 5, 2)
    base = np.array(col)[None, None, :] * (weave * fade)[..., None]
    grime = np.array([0.22, 0.19, 0.15])[None, None, :]
    dm = np.clip((dirt - 0.45) * 2.2, 0, 1)[..., None] * 0.65
    edge = np.minimum.reduce([xx, yy, 1 - xx, 1 - yy])
    hem = (edge < 0.012)[..., None]
    rgb = base * (1 - dm) + grime * dm
    rgb = np.where(hem, rgb * 0.75, rgb)
    for gx in np.linspace(0.03, 0.97, 9):          # grommets along the hem
        for (cx, cy) in ((gx, 0.006), (gx, 0.994), (0.006, gx), (0.994, gx)):
            m = ((xx - cx) ** 2 + (yy - cy) ** 2) < 0.006 ** 2
            rgb[m] = [0.55, 0.5, 0.4]
    alb = save_img(name + '_albedo', rgb)
    orm = np.dstack([np.ones((n, n)), 0.55 + 0.35 * dm[..., 0] + 0.05 * weave, np.zeros((n, n))])
    return alb, save_img(name + '_orm', orm)


def material(name, alb, orm, rough_only=False):
    m = bpy.data.materials.new(name); m.use_nodes = True
    nt = m.node_tree; bsdf = nt.nodes['Principled BSDF']
    ta = nt.nodes.new('ShaderNodeTexImage'); ta.image = alb
    nt.links.new(ta.outputs['Color'], bsdf.inputs['Base Color'])
    to = nt.nodes.new('ShaderNodeTexImage'); to.image = orm; to.image.colorspace_settings.name = 'Non-Color'
    sep = nt.nodes.new('ShaderNodeSeparateColor')
    nt.links.new(to.outputs['Color'], sep.inputs['Color'])
    nt.links.new(sep.outputs['Green'], bsdf.inputs['Roughness']); nt.links.new(sep.outputs['Blue'], bsdf.inputs['Metallic'])
    return m


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def box(name, loc, size):
    bpy.ops.mesh.primitive_cube_add(location=loc)
    o = bpy.context.object; o.name = name; o.scale = (size[0] / 2, size[1] / 2, size[2] / 2)
    bpy.ops.object.transform_apply(scale=True)
    o.modifiers.new('col', 'COLLISION'); o.collision.thickness_outer = 0.01; o.collision.cloth_friction = 8
    return o


def drape(name, colliders, size=(2.6, 2.2), z0=1.2, frames=90, seed=0, col=(0.08, 0.22, 0.48), rot=0.0, offset=(0, 0)):
    clear()
    for i, (loc, sz) in enumerate(colliders):
        box('c%d' % i, loc, sz)
    box('ground', (0, 0, -0.5), (8, 8, 1.0))
    bpy.ops.mesh.primitive_grid_add(x_subdivisions=72, y_subdivisions=62, size=1, location=(offset[0], offset[1], z0))
    t = bpy.context.object; t.name = name; t.scale = (size[0], size[1], 1); t.rotation_euler = (0, 0, rot)
    bpy.ops.object.transform_apply(scale=True, rotation=True)
    r = random.Random(seed)
    for v in t.data.vertices:       # slight initial wrinkles so it folds irregularly
        v.co.z += r.uniform(-0.01, 0.01)
    cl = t.modifiers.new('cloth', 'CLOTH'); s = cl.settings
    s.quality = 6; s.mass = 0.4; s.tension_stiffness = 12; s.compression_stiffness = 12; s.bending_stiffness = 0.4
    cl.collision_settings.distance_min = 0.008; cl.collision_settings.use_self_collision = True
    cl.collision_settings.self_distance_min = 0.006
    sc = bpy.context.scene; sc.frame_start = 1; sc.frame_end = frames
    cl.point_cache.frame_end = frames
    for f in range(1, frames + 1):
        sc.frame_set(f)
    bpy.context.view_layer.objects.active = t
    bpy.ops.object.modifier_apply(modifier='cloth')
    sm = t.modifiers.new('thick', 'SOLIDIFY'); sm.thickness = 0.004
    bpy.ops.object.modifier_apply(modifier='thick')
    bpy.ops.object.shade_smooth()
    for o in list(bpy.data.objects):
        if o != t:
            bpy.data.objects.remove(o)
    alb, orm = tarp_textures(name, col)
    t.data.materials.append(material('M_' + name, alb, orm))
    # origin at the bottom centre
    zmin = min(v.co.z for v in t.data.vertices)
    for v in t.data.vertices:
        v.co.z -= zmin
    bpy.ops.export_scene.gltf(filepath=f'{OUT}/{name}.glb', export_format='GLB', use_selection=False, export_apply=True)
    print('TARP', name, len(t.data.vertices))


# tarp over a pallet stack (1.2 x 1.0 x 0.75), blue
drape('clt_tarp_stack', [((0, 0, 0.375), (1.2, 1.0, 0.75))], size=(2.4, 2.0), z0=0.95, seed=1, col=(0.07, 0.2, 0.46))
# tarp over two crates of different heights, olive green
drape('clt_tarp_crates', [((-0.35, 0, 0.3), (0.7, 0.8, 0.6)), ((0.45, 0.05, 0.42), (0.75, 0.7, 0.84))], size=(2.3, 1.9), z0=1.1, seed=2,
      col=(0.17, 0.2, 0.1), rot=0.2)
# tarp crumpled on the ground over a few lumps (blown off / discarded), faded blue
drape('clt_tarp_ground', [((-0.4, 0.2, 0.08), (0.4, 0.3, 0.16)), ((0.5, -0.3, 0.06), (0.3, 0.5, 0.12)), ((0.1, 0.5, 0.1), (0.25, 0.25, 0.2))],
      size=(2.0, 1.6), z0=0.35, seed=3, col=(0.12, 0.27, 0.5), rot=0.5)
