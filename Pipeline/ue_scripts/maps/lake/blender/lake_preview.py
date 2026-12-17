# W14 LAKE props: re-import every GLB listed in gen/manifest.json, validate it against the manifest (bounds, slot
# names, triangle count, UV0, COLOR_0 where expected) and render Workbench contact sheets:
#   ~/.cache/ue_destruction/wave14/lake/shots/blender_props.jpg  (every asset + assemblies, 1.8 m box for scale)
#   ~/.cache/ue_destruction/wave14/lake/shots/blender_reeds.jpg  (reed close-ups, wind-weight view, a shoreline belt)
#   ~/tools/bin/blender -b --factory-startup --python lake_preview.py -- [--sheet props|reeds|none] [--tiles DIR]
# (tiles go to a temp dir that is removed afterwards unless --tiles DIR is given)
import bpy, json, math, os, random, re, shutil, struct, sys, tempfile, time
import numpy as np
from mathutils import Vector, Matrix

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lake_props_lib import SLOTS
GEN = "/mnt/c/Users/confido_employee/ue_assets_w14/lake/gen"
SHOTS = os.path.expanduser("~/.cache/ue_destruction/wave14/lake/shots")
argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
SHEETS = ["props", "reeds"]
if "--sheet" in argv:
    SHEETS = [argv[argv.index("--sheet") + 1]]
KEEP_TILES = "--tiles" in argv
TILES = argv[argv.index("--tiles") + 1] if KEEP_TILES else tempfile.mkdtemp(prefix="lake_tiles_")
TW, TH = 560, 420
man = json.load(open(os.path.join(GEN, "manifest.json")))
sc = bpy.context.scene


def clear():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o, do_unlink=True)
    for m in list(bpy.data.meshes):
        if m.users == 0:
            bpy.data.meshes.remove(m)


_cache = {}


def load(name):
    """import SM_Lake_<name>.glb once; returns the mesh object (kept hidden as a template)"""
    if name in _cache:
        return _cache[name]
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=os.path.join(GEN, name + ".glb"))
    new = [o for o in bpy.data.objects if o not in before]
    meshes = [o for o in new if o.type == "MESH"]
    for o in new:
        if o.type != "MESH":
            bpy.data.objects.remove(o, do_unlink=True)
    assert len(meshes) == 1, "%s: %d mesh objects" % (name, len(meshes))
    ob = meshes[0]
    bpy.context.view_layer.update()
    ob.data.transform(ob.matrix_world)
    ob.matrix_world = Matrix.Identity(4)
    ob.hide_render = True
    ob.hide_set(True)
    for m in ob.data.materials:          # preview colour = slot colour (COLOR_0 is data, not a tint)
        base = re.sub(r"\.\d{3}$", "", m.name) if m else None
        if base in SLOTS:
            c = SLOTS[base].get("preview", SLOTS[base]["tint"])
            m.diffuse_color = (min(c[0], 1), min(c[1], 1), min(c[2], 1), 1)
    _cache[name] = ob
    return ob


# ------------------------------------------------------------------------------------------------ validation
def glb_json(path):
    """the glTF JSON chunk of a .glb"""
    with open(path, "rb") as fh:
        magic, ver, ln = struct.unpack("<4sII", fh.read(12))
        clen, ctype = struct.unpack("<I4s", fh.read(8))
        assert magic == b"glTF" and ctype == b"JSON"
        return json.loads(fh.read(clen))


def validate():
    clear()
    _cache.clear()
    bad = 0
    for name, rec in man["meshes"].items():
        ob = load(name)
        me = ob.data
        vs = [v.co for v in me.vertices]
        mn = [min(v[i] for v in vs) for i in range(3)]
        mx = [max(v[i] for v in vs) for i in range(3)]
        tris = sum(len(p.vertices) - 2 for p in me.polygons)
        gj = glb_json(os.path.join(GEN, name + ".glb"))
        slots = [m["name"] for m in gj.get("materials", [])]
        prims = [pr for m in gj["meshes"] for pr in m["primitives"]]
        gl_tris = sum(gj["accessors"][pr["indices"]]["count"] for pr in prims) // 3
        if gl_tris != tris:
            print("   ! glb index count %d tris vs re-import %d" % (gl_tris, tris))
        if any("extensionsUsed" in gj and "KHR_draco_mesh_compression" in gj["extensionsUsed"] for _ in [0]):
            print("   ! draco compressed")
        if gj.get("images") or gj.get("textures"):
            print("   ! embedded images/textures present")
        if len(gj["meshes"]) != 1 or len(gj["nodes"]) != 1:
            print("   ! %d meshes / %d nodes in the glb" % (len(gj["meshes"]), len(gj["nodes"])))
        uv = len(me.uv_layers) > 0 and all("TEXCOORD_0" in pr["attributes"] for pr in prims)
        cols = [a.name for a in me.color_attributes]
        errs = []
        if max(abs(a - b) for a, b in zip(mn, rec["bounds_min"])) > 0.003 or \
                max(abs(a - b) for a, b in zip(mx, rec["bounds_max"])) > 0.003:
            errs.append("bounds %s..%s vs %s..%s" % ([round(x, 3) for x in mn], [round(x, 3) for x in mx],
                                                     rec["bounds_min"], rec["bounds_max"]))
        if tris != rec["tris"]:
            errs.append("tris %d vs %d" % (tris, rec["tris"]))
        if sorted(slots) != sorted(rec["slots"]):
            errs.append("slots %s vs %s" % (slots, rec["slots"]))
        if not uv:
            errs.append("no UV0")
        wants_col = "COLOR_0" in rec["notes"]
        if wants_col and not cols:
            errs.append("missing COLOR_0")
        if not wants_col and cols:
            errs.append("unexpected colour attributes %s" % cols)
        extra = ""
        if cols:
            a = me.color_attributes[0]
            arr = np.zeros(len(a.data) * 4, dtype=np.float32)
            a.data.foreach_get("color", arr)
            arr = arr.reshape(-1, 4)
            extra = " COLOR_0 R %.2f..%.2f G %.2f..%.2f" % (arr[:, 0].min(), arr[:, 0].max(), arr[:, 1].min(),
                                                           arr[:, 1].max())
        print("VALID %-24s %s size %s tris %5d slots %d%s" % (name, "OK " if not errs else "BAD", rec["size"], tris,
                                                             len(slots), extra))
        for e in errs:
            print("   !", e)
        bad += bool(errs)
    print("VALIDATION %d meshes, %d with problems" % (len(man["meshes"]), bad))
    return bad


# ------------------------------------------------------------------------------------------------ render setup
def setup():
    sc.render.engine = "BLENDER_WORKBENCH"
    sc.render.resolution_x, sc.render.resolution_y = TW, TH
    sc.render.resolution_percentage = 100
    sc.display.render_aa = "8"
    sh = sc.display.shading
    sh.light = "STUDIO"
    sh.color_type = "MATERIAL"
    sh.show_shadows = True
    sh.shadow_intensity = 0.45
    sh.show_cavity = True
    sh.cavity_type = "BOTH"
    sh.show_specular_highlight = True
    sc.display.light_direction = (0.45, -0.35, 0.82)
    sc.view_settings.view_transform = "Standard"
    w = bpy.data.worlds.new("w")
    w.color = (0.50, 0.58, 0.68)
    sc.world = w
    r = sc.render
    r.use_stamp = True
    for k in ("date", "time", "render_time", "frame", "frame_range", "memory", "hostname", "camera", "lens",
              "scene", "marker", "filename", "sequencer_strip"):
        try:
            setattr(r, "use_stamp_" + k, False)
        except Exception:
            pass
    r.use_stamp_note = True
    r.stamp_font_size = 15
    r.image_settings.file_format = "PNG"


def solid_mat(name, col):
    m = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    m.diffuse_color = (col[0], col[1], col[2], 1)
    return m


def add_box(name, mn, mx, col):
    bpy.ops.mesh.primitive_cube_add(size=1)
    o = bpy.context.active_object
    o.name = name
    o.scale = [mx[i] - mn[i] for i in range(3)]
    o.location = [(mx[i] + mn[i]) / 2 for i in range(3)]
    o.data.materials.append(solid_mat(name + "_m", col))
    return o


def render_tile(path, label, items, d=(0.55, -1.0, 0.42), color="MATERIAL", ground=True, ground_z=None, box=True,
                fit=1.0, target=None, lens=50, cull=True, box_at=None):
    """items: [(name, Matrix)] instanced from the imported templates"""
    tmp = []
    mn = Vector((1e9, 1e9, 1e9)); mx = -mn.copy()
    for (name, M) in items:
        src = load(name)
        o = src.copy()
        o.hide_render = False
        bpy.context.scene.collection.objects.link(o)
        o.hide_set(False)
        o.matrix_world = M
        tmp.append(o)
        co = np.empty(len(src.data.vertices) * 3, dtype=np.float64)
        src.data.vertices.foreach_get("co", co)
        co = co.reshape(-1, 3)
        R = np.array(M.to_3x3()); t = np.array(M.translation)
        w = co @ R.T + t
        mn = Vector(np.minimum(np.array(mn), w.min(0))); mx = Vector(np.maximum(np.array(mx), w.max(0)))
    for o in tmp:
        for m in o.data.materials:
            if m:
                m.use_backface_culling = cull and m.use_backface_culling
    gz = mn.z if ground_z is None else ground_z
    if box:
        bx = box_at if box_at is not None else (mn.x - 0.55, mn.y - 0.1)
        tmp.append(add_box("scale", (bx[0] - 0.225, bx[1] - 0.15, gz), (bx[0] + 0.225, bx[1] + 0.15, gz + 1.8),
                           (0.55, 0.55, 0.6)))
        mn = Vector((min(mn.x, bx[0] - 0.25), min(mn.y, bx[1] - 0.2), min(mn.z, gz)))
        mx = Vector((max(mx.x, bx[0] + 0.25), max(mx.y, bx[1] + 0.2), max(mx.z, gz + 1.8)))
    if ground:
        g = add_box("ground", (-400, -400, gz - 0.02), (400, 400, gz), (0.27, 0.27, 0.26))
        tmp.append(g)
    c = (mn + mx) / 2 if target is None else Vector(target)
    rad = max(0.3, (mx - mn).length / 2) * fit
    cam = bpy.data.cameras.new("cam")
    cam.lens = lens
    cam.clip_start = 0.02
    cam.clip_end = 2000
    co = bpy.data.objects.new("cam", cam)
    sc.collection.objects.link(co)
    vfov = 2 * math.atan(math.tan(cam.angle / 2) * TH / TW)
    dv = Vector(d).normalized()
    co.location = c + dv * (rad / math.sin(vfov / 2) * 1.02)
    co.rotation_euler = (c - co.location).to_track_quat("-Z", "Y").to_euler()
    sc.camera = co
    sc.display.shading.color_type = color
    sc.render.stamp_note_text = label
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)
    for o in tmp:
        bpy.data.objects.remove(o, do_unlink=True)
    bpy.data.objects.remove(co, do_unlink=True)
    return path


def sheet(paths, out, cols):
    rows = (len(paths) + cols - 1) // cols
    W, H = cols * TW, rows * TH
    arr = np.full((H, W, 4), 1.0, dtype=np.float32)
    arr[..., :3] = 0.12
    for k, p in enumerate(paths):
        im = bpy.data.images.load(p)
        px = np.empty(im.size[0] * im.size[1] * 4, dtype=np.float32)
        im.pixels.foreach_get(px)
        px = px.reshape(im.size[1], im.size[0], 4)
        r, c = k // cols, k % cols
        y0 = H - (r + 1) * TH
        arr[y0:y0 + im.size[1], c * TW:c * TW + im.size[0]] = px
        bpy.data.images.remove(im)
    img = bpy.data.images.new("sheet", W, H)
    img.pixels.foreach_set(arr.ravel())
    img.filepath_raw = out
    img.file_format = "JPEG"
    sc.render.image_settings.quality = 88
    img.save()
    bpy.data.images.remove(img)
    print("SHEET", out, "%dx%d" % (W, H))


def T(x=0, y=0, z=0, rz=0.0):
    return Matrix.Translation((x, y, z)) @ Matrix.Rotation(rz, 4, "Z")


I4 = Matrix.Identity(4)


def props_tiles():
    tl = []
    def add(label, items, **kw):
        tl.append((label, items, kw))
    have = set(man["meshes"])
    def h(*names):
        return all(("SM_Lake_" + n) in have for n in names)
    for n in ("Reed_A", "Reed_B", "Reed_C"):
        if h(n):
            add(n, [("SM_Lake_" + n, I4)], cull=False)
    if h("HayBale"):
        add("HayBale", [("SM_Lake_HayBale", I4)])
        add("HayBale end face", [("SM_Lake_HayBale", I4)], d=(1.0, -0.45, 0.3), box=False)
    for n in ("RowingBoat", "Dinghy", "Launch"):
        if h(n):
            add(n + " (waterline z 0)", [("SM_Lake_" + n, I4)], d=(0.7, -1.0, 0.35))
            add(n + " top", [("SM_Lake_" + n, I4)], d=(-0.35, -0.5, 1.0), box=False)
    if h("Buoy"):
        add("Buoy", [("SM_Lake_Buoy", I4)])
    if h("Mower"):
        add("Mower", [("SM_Lake_Mower", I4)])
        add("Mower rear", [("SM_Lake_Mower", I4)], d=(-0.8, 0.7, 0.5), box=False)
    if h("Caravan"):
        add("Caravan door side (-Y)", [("SM_Lake_Caravan", I4)], d=(0.55, -1.0, 0.3))
        add("Caravan +Y side / rear", [("SM_Lake_Caravan", I4)], d=(-0.8, 1.0, 0.45), box=False)
    for n in ("Tent_Ridge", "Tent_Dome"):
        if h(n):
            add(n, [("SM_Lake_" + n, I4)], d=(0.8, -1.0, 0.45))
    if h("Flag", "FlagPole_6m"):
        add("FlagPole_6m + Flag", [("SM_Lake_FlagPole_6m", I4), ("SM_Lake_Flag", T(0.045, 0, 4.95))],
            d=(0.5, -1.0, 0.25))
        add("Flag (closed slab)", [("SM_Lake_Flag", I4)], d=(0.3, -1.0, 0.2), box=False)
    if h("Railing_2m5", "Railing_Post"):
        add("Railing: 3 panels + end post", [("SM_Lake_Railing_2m5", T(2.5 * k)) for k in range(3)] +
            [("SM_Lake_Railing_Post", T(7.5))], d=(0.35, -1.0, 0.3))
        add("Railing_2m5 close", [("SM_Lake_Railing_2m5", I4)], d=(0.25, -1.0, 0.25), box=False, fit=0.55,
            target=(0.4, 0, 0.75))
    if h("Fountain_RimSeg", "Fountain_Centre", "Fountain_Floor", "Fountain_Water"):
        items = [("SM_Lake_Fountain_RimSeg", T(rz=k * math.pi / 4)) for k in range(8)]
        items += [("SM_Lake_Fountain_Centre", I4), ("SM_Lake_Fountain_Floor", I4), ("SM_Lake_Fountain_Water", I4)]
        add("Fountain assembled (8 rim segs)", items, d=(0.5, -1.0, 0.55), ground_z=0.0, box_at=(-7.3, -1.0))
        add("Fountain_RimSeg + Centre (no water)", [("SM_Lake_Fountain_RimSeg", I4), ("SM_Lake_Fountain_Centre", I4),
                                                     ("SM_Lake_Fountain_Floor", I4)], d=(-0.3, -1.0, 0.4),
            ground_z=0.0, box_at=(2.0, -1.5))
    return tl


def reeds_tiles():
    tl = []
    for n in ("Reed_A", "Reed_B", "Reed_C"):
        nm = "SM_Lake_" + n
        if nm not in man["meshes"]:
            continue
        tl.append((n + " close", [(nm, I4)], dict(cull=False, d=(0.6, -1.0, 0.25), box_at=(-0.9, 0.0))))
        tl.append((n + " wind weight R (vertex colour)", [(nm, I4)], dict(cull=False, color="VERTEX",
                                                                           d=(0.0, -1.0, 0.15), box=False)))
    names = [n for n in ("SM_Lake_Reed_A", "SM_Lake_Reed_B", "SM_Lake_Reed_C") if n in man["meshes"]]
    if names:
        rng = random.Random(7)
        items = []
        for i in range(70):
            x = rng.uniform(-6, 6)
            y = rng.uniform(-1.2, 1.2) + 0.4 * math.sin(x * 0.5)
            items.append((rng.choice(names), T(x, y, 0, rng.uniform(0, math.tau)) @ Matrix.Scale(rng.uniform(0.85, 1.15), 4)))
        tl.append(("shoreline belt (70 clumps) ~14 m", items, dict(cull=False, d=(0.2, -1.0, 0.22), box_at=(-6.8, -1.6))))
        tl.append(("belt top-down", items, dict(cull=False, d=(0.0, -0.15, 1.0), box=False)))
    return tl


def inspect(specs, res):
    """--inspect name:dx,dy,dz[:fit[:tx,ty,tz]] ... -> PNGs in the tiles dir (debug close-ups)"""
    global TW, TH
    TW, TH = res
    clear()
    setup()
    for k, sp in enumerate(specs):
        f = sp.split(":")
        kw = dict(d=tuple(float(v) for v in f[1].split(",")), box=False, cull=True)
        if len(f) > 2:
            kw["fit"] = float(f[2])
        if len(f) > 3:
            kw["target"] = tuple(float(v) for v in f[3].split(","))
        p = os.path.join(TILES, "inspect_%02d.png" % k)
        render_tile(p, sp, [("SM_Lake_" + f[0], I4)], **kw)
        print("INSPECT", p)


def main():
    t0 = time.time()
    if "--inspect" in argv:
        i = argv.index("--inspect")
        inspect([a for a in argv[i + 1:] if not a.startswith("--")], (1200, 900))
        return
    bad = validate()
    if SHEETS == ["none"]:
        return
    setup()
    os.makedirs(TILES, exist_ok=True)
    for sh in SHEETS:
        tiles = props_tiles() if sh == "props" else reeds_tiles()
        paths = []
        for k, (label, items, kw) in enumerate(tiles):
            p = os.path.join(TILES, "%s_%02d.png" % (sh, k))
            render_tile(p, label, items, **kw)
            paths.append(p)
        cols = 6 if sh == "props" else 4
        sheet(paths, os.path.join(SHOTS, "blender_%s.jpg" % sh), cols)
    if not KEEP_TILES:
        shutil.rmtree(TILES, ignore_errors=True)
    print("PREVIEW done in %.0fs (validation problems: %d)" % (time.time() - t0, bad))


main()
