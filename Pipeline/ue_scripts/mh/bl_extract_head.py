# W9 MHGEN (Blender, headless): extract the BR (MakeHuman) head of a variant as conform data for the MetaHuman Creator.
#   blender -b --python bl_extract_head.py -- <variant> <out_dir> [--portrait]
# Writes <out_dir>/<v>/head_skin.json: skin-only vertices (UE cm, UE axes: x, -y, z of Blender world * 100) + triangles,
# the neck ring loop (vertex ids, ordered), eye centres / radii, mouth corners, neck-band albedo (linear + sRGB), and
# (with --portrait) a front portrait PNG of the textured BR head + the camera used (UE frame) for landmark tracking.
# Sources are OUR generated fictional MakeHuman/MPFB heads (CC0 assets); nothing here comes from a photo.
import bpy, bmesh, json, math, os, sys
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1:]
V = argv[0]
OUT = os.path.join(argv[1], V)
PORTRAIT = "--portrait" in argv
os.makedirs(OUT, exist_ok=True)
ROOT = "/mnt/c/Users/confido_employee"
H3 = f"{ROOT}/ue_assets_human3/{V}/BRH_{V}_head.fbx"
SRC = f"{ROOT}/ue_assets_human2" if V.endswith("h") else f"{ROOT}/ue_assets_human"
MAN = json.load(open(f"{SRC}/{V}/manifest.json"))
TEX = f"{SRC}/tex"

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=H3)
head = [o for o in bpy.data.objects if o.type == "MESH"][0]
arm = [o for o in bpy.data.objects if o.type == "ARMATURE"][0]
me = head.data
mw = head.matrix_world.copy()
mats = [m.name if m else "" for m in me.materials]


def ue(co):
    w = mw @ co
    return [w.x * 100.0, -w.y * 100.0, w.z * 100.0]


# ---- skin-only mesh --------------------------------------------------------------------------------------------
skin_mi = mats.index("skin")
used = {}
verts = []
tris = []
uvl = me.uv_layers[0].data if me.uv_layers else None
vuv = {}
for p in me.polygons:
    if p.material_index != skin_mi:
        continue
    ids = []
    for li in p.loop_indices:
        vi = me.loops[li].vertex_index
        if vi not in used:
            used[vi] = len(verts)
            verts.append(ue(me.vertices[vi].co))
            if uvl:
                vuv[used[vi]] = tuple(uvl[li].uv)
        ids.append(used[vi])
    for k in range(1, len(ids) - 1):  # fan; Blender polygon winding is CCW (outward) in a right-handed frame
        tris.append([ids[0], ids[k], ids[k + 1]])
# UE is left-handed (y flipped): flip the winding so normals stay outward in UE
tris = [[a, c, b] for a, b, c in tris]

# ---- boundary loops (open edges of the skin part) ---------------------------------------------------------------
edge_count = {}
for t in tris:
    for a, b in ((t[0], t[1]), (t[1], t[2]), (t[2], t[0])):
        k = (min(a, b), max(a, b))
        edge_count[k] = edge_count.get(k, 0) + 1
bedges = [k for k, c in edge_count.items() if c == 1]
adj = {}
for a, b in bedges:
    adj.setdefault(a, []).append(b)
    adj.setdefault(b, []).append(a)
loops = []
seen = set()
for s in adj:
    if s in seen:
        continue
    loop = [s]
    seen.add(s)
    prev, cur = None, s
    while True:
        nxt = [n for n in adj[cur] if n != prev and n not in seen]
        if not nxt:
            break
        prev, cur = cur, nxt[0]
        loop.append(cur)
        seen.add(cur)
    loops.append(loop)
loops.sort(key=lambda L: sum(verts[i][2] for i in L) / len(L))
ring = loops[0]  # the lowest loop = the neck cap seam at neck_02
rc = [sum(verts[i][k] for i in ring) / len(ring) for k in range(3)]
ring_r = sum(math.dist(verts[i], rc) for i in ring) / len(ring)

# ---- eyes / mouth references ------------------------------------------------------------------------------------
def part_verts(name):
    mi = mats.index(name) if name in mats else -1
    vs = set()
    for p in me.polygons:
        if p.material_index == mi:
            vs.update(p.vertices)
    return [ue(me.vertices[i].co) for i in vs]


eyes = part_verts("eyes")
eye = {}
for side, sel in (("L", lambda v: v[0] > 0), ("R", lambda v: v[0] < 0)):
    pts = [v for v in eyes if sel(v)]
    if pts:
        c = [sum(p[k] for p in pts) / len(pts) for k in range(3)]
        eye[side] = {"center": c, "radius": max(math.dist(p, c) for p in pts), "n": len(pts)}
teeth = part_verts("teeth")
tb = [[min(v[k] for v in teeth) for k in range(3)], [max(v[k] for v in teeth) for k in range(3)]] if teeth else None

# ---- neck-band albedo (skin texture sampled at the UVs of skin verts 1-4 cm above the ring) ----------------------
alb = None
skin_d = MAN["materials"]["skin"]["D"]
tp = os.path.join(TEX, skin_d)
if os.path.exists(tp) and vuv:
    img = bpy.data.images.load(tp)
    W, Hh = img.size
    px = img.pixels[:]  # linear float RGBA (Blender converts sRGB textures to linear on access? no: raw = sRGB-encoded)
    zr = rc[2]
    acc = [0.0, 0.0, 0.0]
    n = 0
    for i, v in enumerate(verts):
        if zr + 1.0 <= v[2] <= zr + 4.0 and i in vuv:
            u, w_ = vuv[i]
            x = min(W - 1, max(0, int(u * W)))
            y = min(Hh - 1, max(0, int(w_ * Hh)))
            o = (y * W + x) * 4
            for k in range(3):
                acc[k] += px[o + k]
            n += 1
    if n:
        srgb = [a / n for a in acc]
        lin = [((c + 0.055) / 1.055) ** 2.4 if c > 0.04045 else c / 12.92 for c in srgb]
        alb = {"texture": skin_d, "samples": n, "srgb": srgb, "linear": lin, "colorspace": img.colorspace_settings.name}

joints = {b.name: [(arm.matrix_world @ b.head_local).x * 100, -(arm.matrix_world @ b.head_local).y * 100,
                   (arm.matrix_world @ b.head_local).z * 100] for b in arm.data.bones}
res = {"variant": V, "src": H3, "units": "UE cm, UE axes (x right, y forward(face), z up)",
       "n_verts": len(verts), "n_tris": len(tris), "verts": verts, "tris": tris,
       "ring": ring, "ring_center": rc, "ring_radius_cm": ring_r, "n_loops": len(loops),
       "loop_sizes": [len(L) for L in loops], "eyes": eye, "teeth_bbox": tb, "neck_albedo": alb,
       "joints": {k: joints[k] for k in joints if k in ("root", "pelvis", "spine_04", "spine_05", "neck_01", "neck_02", "head")},
       "joints_all": joints, "uv": {str(k): list(v) for k, v in vuv.items()}}
with open(os.path.join(OUT, "head_skin.json"), "w") as f:
    json.dump(res, f)
print("BRMH extract", V, "verts", len(verts), "tris", len(tris), "loops", [len(L) for L in loops][:8], "ring_c", rc,
      "ring_r", ring_r, "eyes", {k: v["center"] for k, v in eye.items()}, "albedo", alb)

# ---- optional textured portrait for 2D landmark tracking ---------------------------------------------------------
if PORTRAIT:
    sc = bpy.context.scene
    for sk in (me.shape_keys.key_blocks if me.shape_keys else []):
        sk.value = 0.0
    def tex_mat(name, fn, alpha=False):
        m = bpy.data.materials.new(name)
        m.use_nodes = True
        nt = m.node_tree
        bsdf = nt.nodes.get("Principled BSDF")
        p = os.path.join(TEX, fn) if fn else None
        if p and os.path.exists(p):
            t = nt.nodes.new("ShaderNodeTexImage")
            t.image = bpy.data.images.load(p)
            nt.links.new(t.outputs["Color"], bsdf.inputs["Base Color"])
            if alpha:
                nt.links.new(t.outputs["Alpha"], bsdf.inputs["Alpha"])
                m.blend_method = "HASHED" if hasattr(m, "blend_method") else None
        bsdf.inputs["Roughness"].default_value = 0.55
        tint = MAN["materials"].get(name[3:], {}).get("tint") if isinstance(MAN["materials"].get(name[3:]), dict) else None
        if tint and p and os.path.exists(p):
            mix = nt.nodes.new("ShaderNodeMixRGB"); mix.blend_type = "MULTIPLY"; mix.inputs[0].default_value = 1.0
            mix.inputs[2].default_value = (tint[0] * 2.2, tint[1] * 2.2, tint[2] * 2.2, 1)
            nt.links.new(t.outputs["Color"], mix.inputs[1]); nt.links.new(mix.outputs[0], bsdf.inputs["Base Color"])
        return m
    for i, mn in enumerate(mats):
        info = MAN["materials"].get(mn, {})
        fn = info.get("D") if isinstance(info, dict) else None
        me.materials[i] = tex_mat("bl_" + mn, fn, alpha=mn in ("eyebrows", "eyelashes", "hair"))
    # camera in front of the face: Blender looks along +Y toward a face that looks along -Y
    eyec = Vector(((eye["L"]["center"][0] + eye["R"]["center"][0]) / 200.0, -(eye["L"]["center"][1]) / 100.0,
                   (eye["L"]["center"][2] + eye["R"]["center"][2]) / 200.0))
    target = Vector((0.0, eyec.y, eyec.z - 0.035))
    dist = 0.75
    cam_d = bpy.data.cameras.new("cam")
    fov = 22.0
    cam_d.angle = math.radians(fov)
    cam = bpy.data.objects.new("cam", cam_d)
    sc.collection.objects.link(cam)
    cam.location = Vector((0.0, target.y - dist, target.z))
    cam.rotation_euler = (math.radians(90), 0, 0)
    sc.camera = cam
    for nm, loc, e in (("key", (0.6, -1.2, 1.9), 60), ("fill", (-0.8, -1.0, 1.7), 30), ("top", (0, -0.3, 2.6), 20)):
        ld = bpy.data.lights.new(nm, "AREA"); ld.energy = e; ld.size = 1.0
        lo = bpy.data.objects.new(nm, ld); lo.location = loc; sc.collection.objects.link(lo)
        lo.rotation_euler = (Vector(target) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
    world = bpy.data.worlds.new("w"); sc.world = world; world.use_nodes = True
    world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.35, 0.35, 0.37, 1)
    sc.view_settings.view_transform = "Standard"
    sc.render.engine = "CYCLES"
    sc.cycles.samples = 48
    sc.cycles.device = "CPU"
    sc.render.resolution_x = 1024
    sc.render.resolution_y = 1024
    sc.render.film_transparent = False
    sc.render.filepath = os.path.join(OUT, "portrait.png")
    bpy.ops.render.render(write_still=True)
    camj = {"location_ue": [cam.location.x * 100, -cam.location.y * 100, cam.location.z * 100],
            "rotation_ue": {"pitch": 0.0, "yaw": -90.0, "roll": 0.0}, "fov_deg": fov,
            "image": [sc.render.resolution_x, sc.render.resolution_y]}
    with open(os.path.join(OUT, "portrait_cam.json"), "w") as f:
        json.dump(camj, f, indent=1)
    print("BRMH portrait", camj)
