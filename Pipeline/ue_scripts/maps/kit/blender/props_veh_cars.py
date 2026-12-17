# W14 KIT props: downloaded BlenderKit cars -> normalised SM_Prop_<name>.glb
#   blender -b --factory-startup --python props_veh_cars.py -- <name> [<name> ...]
# Pipeline: import (Draco/WebP) -> bake parenting -> drop interiors / badges / bolts by regex -> classify every source
# material into 6 destruction-class materials (CarBody_ Glass_ Tyre_ Alumin_ Light_ Plastic_) -> each source material
# keeps its own look as a cell of a per-class palette texture (colour sampled from its texture at the face UVs, plus
# roughness / metallic in an ORM palette) -> nose to +X, uniform scale to the target length, bottom centre at the
# origin -> [derived cars: geometry edits in props_veh_derive.py] -> area-weighted Decimate COLLAPSE to the tri budget
# -> props_lib.finish().
# car_estate / car_suv are fictional vehicles derived from the car_sedan source (base="car_sedan", derive=...): no
# other download is used for them (the earlier Audi RS6 / Toyota LC200 downloads are no longer used).
import bpy, bmesh, json, math, os, re, sys
import numpy as np
from mathutils import Vector, Matrix
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import props_lib as L
import props_veh_derive as D

BK = "/mnt/c/Users/confido_employee/ue_assets_w14/kit/bk"
COMMON_DROP = r"bolt|\bnut|weld|fluid|brake ?pad|snapping|lattice|engine|suspension|spring|shock|piston|caliper bolt"
BADGE = r"emblem|badge|logo|brand|lettering|letters|\btext|audi|toyota|lexus|land ?cruiser|\brs ?6|quattro|v8\b|neoplan"
CARS = {
    "car_sedan": dict(id="d3d94329-838b-46c3-9cc1-1e07c4c7b705", front="-y", paint=(0.035, 0.06, 0.12), paint_all=True,
                      cls=[(r"^basemesh\.04[56] ", 4)], colour=[(r"^basemesh\.04[56] ", (0.8, 0.05, 0.03))],
                      drop=r"seat|vinyl|wiper|keyhole|side graphic|line fluid|rope|bottom part|license|licence|^car\.0\d\d|^cube|low poly top|steel tube",
                      author="Pierre-Louis Baril", budget=138000),
    "car_estate": dict(base="car_sedan", derive="estate", length=4.7, paint=(0.035, 0.037, 0.04), budget=140000,
                       colour=[(r"^basemesh\.04[56] ", (0.8, 0.05, 0.03)), (r"^handle", (0.05, 0.05, 0.055))],
                       note_extra="; fictional estate derived from the car_sedan source in Blender (props_veh_derive.py): glasshouse "
                                  "cut at the beltline and rebuilt as a wagon (long roof, quarter glass, raked tailgate), new tail "
                                  "lamps / light bar, blank plate, roof rails; no other download used"),
    "car_suv": dict(base="car_sedan", derive="suv", length=4.7, paint=(0.02, 0.06, 0.035), budget=140000,
                    colour=[(r"^basemesh\.04[56] ", (0.8, 0.05, 0.03)), (r"^handle", (0.05, 0.05, 0.055))],
                    note_extra="; fictional mid-size SUV derived from the car_sedan source in Blender (props_veh_derive.py): "
                               "+9% wheels, +10 cm ride, taller doors, new taller / boxier glasshouse with upright tailgate, "
                               "matte black arch / sill / bumper cladding, skid plates, roof rails, new tail lamps, blank plate; "
                               "no other download used"),
}
CLS = ["CarBody_Paint", "Glass_Window", "Tyre_Rubber", "Alumin_Wheel", "Light_Lamp", "Plastic_Trim"]
R_LIGHT = r"headl|taill|tail ?light|tailight|lamp|lens|indicator|signal|reflector|blinker|\bled\b|drl|spotlight|carlight|turn ?sig|fog|light"
R_GLASS = r"glass|window|windshield|windsield|windscreen|vidrio|cristal|backlite"
R_TYRE = r"tyre|tire|sidewall|rubber|pilotsport|tread|neumatico"
R_RIM = r"\brim|wheel|brake|disc|disk|caliper|\bhub|chrome|nickel|bronze|alumin|steel|exhaust|lug|metal"
R_PLASTIC = r"seat|interior|dash|steer|cuero|leather|plastic|trim|grill|grille|honeycomb|vent|diffuser|bottom|under|wiper|carpet|vinyl|radiator|support|plate|licen|black|frame|seal|chassis|floor|mirror ?glass|handle"


def srgb(c):
    c = max(0.0, min(1.0, c))
    return 12.92 * c if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055


def find_img(sock, depth=0):
    if not sock.is_linked or depth > 4:
        return None
    n = sock.links[0].from_node
    if n.type == "TEX_IMAGE":
        return n.image
    for i in n.inputs:
        if i.type in ("RGBA", "VECTOR", "VALUE") and i.is_linked:
            r = find_img(i, depth + 1)
            if r is not None:
                return r
    return None


_small = {}


def img_px(im):
    """image -> (h, w, 4) float array (stored colour space), downsized to <= 128 px"""
    if im.name in _small:
        return _small[im.name]
    try:
        if im.size[0] > 128 or im.size[1] > 128:
            im.scale(128, 128)
        w, h = im.size
        a = np.empty(w * h * 4, dtype=np.float32)
        im.pixels.foreach_get(a)
        a = a.reshape(h, w, 4)
    except Exception as e:
        print("IMGFAIL", im.name, e)
        a = None
    _small[im.name] = a
    return a


def mat_props(m):
    """linear-ish base colour default (sRGB-encoded), roughness, metallic, transmission, alpha, emission, image"""
    if m is None or not m.node_tree:
        return dict(col=(0.5, 0.5, 0.5), rough=0.5, metal=0.0, trans=0.0, alpha=1.0, emis=0.0, img=None)
    b = next((n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None)
    if b is None:
        return dict(col=(0.5, 0.5, 0.5), rough=0.5, metal=0.0, trans=0.0, alpha=1.0, emis=0.0, img=None)
    c = b.inputs["Base Color"].default_value
    emis = b.inputs["Emission Strength"].default_value if (
        b.inputs["Emission Color"].is_linked or max(b.inputs["Emission Color"].default_value[:3]) > 0.01) else 0.0
    return dict(col=tuple(srgb(x) for x in c[:3]), rough=b.inputs["Roughness"].default_value if not b.inputs["Roughness"].is_linked else None,
                metal=b.inputs["Metallic"].default_value if not b.inputs["Metallic"].is_linked else None,
                trans=b.inputs["Transmission Weight"].default_value, alpha=b.inputs["Alpha"].default_value,
                emis=emis, img=find_img(b.inputs["Base Color"]), alpha_linked=b.inputs["Alpha"].is_linked)


def classify(key, p, cfg):
    for rx, c in cfg.get("cls", []):
        if re.search(rx, key):
            return c
    if re.search(R_LIGHT, key) or p["emis"] > 0.05:
        return 4
    if re.search(R_GLASS, key) and not re.search(r"wiper|frame|seal|trim|rubber", key):
        return 1
    if p["trans"] > 0.5 or p["alpha"] < 0.6:
        return 1
    if re.search(R_TYRE, key):
        return 2
    if re.search(R_RIM, key):
        return 3
    if re.search(R_PLASTIC, key):
        return 5
    return 0


DEF = {0: (0.35, 0.0), 1: (0.05, 0.0), 2: (0.85, 0.0), 3: (0.3, 1.0), 4: (0.1, 0.0), 5: (0.55, 0.0)}


def dbg(tag, objs):
    bpy.context.view_layer.update()
    mn = Vector((1e9,) * 3); mx = Vector((-1e9,) * 3); loose = 0
    for o in objs:
        used = set(v for p in o.data.polygons for v in p.vertices)
        loose += len(o.data.vertices) - len(used)
        for i in used:
            c = o.matrix_world @ o.data.vertices[i].co; mn = Vector(map(min, mn, c)); mx = Vector(map(max, mx, c))
    print("DBG", tag, "loose", loose, "bounds", tuple(round(x, 2) for x in mn), tuple(round(x, 2) for x in mx))


DERIVE = D.DERIVE


def resolve(name):
    cfg = dict(CARS[name])
    if cfg.get("base"):
        b = dict(CARS[cfg["base"]]); b.pop("note_extra", None); b.update(cfg); cfg = b
    return cfg


def build(name):
    cfg = resolve(name)
    L.reset()
    _small.clear()
    tgt = L_PROPS[name]["size"]
    src = os.path.join(BK, cfg["id"], "model.glb")
    bpy.ops.import_scene.gltf(filepath=src)
    bpy.context.view_layer.update()
    obs = [o for o in bpy.data.objects if o.type == "MESH"]
    # bake world transforms into single-user meshes
    mws = {o.name: o.matrix_world.copy() for o in obs}
    for o in obs:
        if o.data.users > 1:
            o.data = o.data.copy()
        if o.data.shape_keys:
            o.shape_key_clear()
        for md in list(o.modifiers):
            o.modifiers.remove(md)
    for o in list(bpy.data.objects):
        if o.type != "MESH":
            continue
        o.parent = None
    for o in obs:
        o.data.transform(mws[o.name])
        if mws[o.name].determinant() < 0:
            o.data.flip_normals()
        o.matrix_world = Matrix.Identity(4)
    for o in list(bpy.data.objects):
        if o.type != "MESH":
            bpy.data.objects.remove(o, do_unlink=True)
    drop_rx = "(" + COMMON_DROP + "|" + BADGE + ("|" + cfg["drop"] if cfg.get("drop") else "") + ")"
    dropped = []
    for o in list(bpy.data.objects):
        ms = " ".join(m.name for m in o.data.materials if m)
        key = (o.name + " | " + ms).lower()
        dims = [max(v.co[i] for v in o.data.vertices) - min(v.co[i] for v in o.data.vertices) for i in range(3)] if len(o.data.vertices) else [0, 0, 0]
        flat_ground = dims[2] < 0.02 and dims[0] > 4 and dims[1] > 4
        if re.search(drop_rx, o.name.lower()) or flat_ground or len(o.data.polygons) == 0:
            dropped.append(o.name)
            bpy.data.objects.remove(o, do_unlink=True)
            continue
        # drop badge material faces inside kept objects
        bad = [i for i, m in enumerate(o.data.materials) if m and re.search(BADGE + "|" + (cfg.get("drop_mat") or "^$"), m.name.lower())]
        if bad:
            bm = bmesh.new(); bm.from_mesh(o.data)
            bmesh.ops.delete(bm, geom=[f for f in bm.faces if f.material_index in bad], context="FACES")
            bm.to_mesh(o.data); bm.free()
            dropped.append(o.name + "[badge faces]")
    obs = [o for o in bpy.data.objects if o.type == "MESH" and len(o.data.polygons)]
    if cfg.get("auto_badge"):
        # small parts on the centreline at the nose / tail = badges (names are generic on some models)
        allv = [v.co for o in obs for v in o.data.vertices]
        ymin, ymax = min(v.y for v in allv), max(v.y for v in allv)
        for o in list(obs):
            vs = [v.co for v in o.data.vertices]
            lo = Vector((min(v.x for v in vs), min(v.y for v in vs), min(v.z for v in vs)))
            hi = Vector((max(v.x for v in vs), max(v.y for v in vs), max(v.z for v in vs)))
            d = hi - lo; c = (hi + lo) / 2
            if max(d) < cfg["auto_badge"] and abs(c.x) < 0.08 and (c.y - ymin < 0.45 or ymax - c.y < 0.45) and c.z > 0.45:
                dropped.append(o.name + "[auto badge %s]" % (tuple(round(x, 2) for x in d),))
                obs.remove(o); bpy.data.objects.remove(o, do_unlink=True)
    print("DROPPED", len(dropped), dropped[:80])
    # ---------------------------------------------------------------- classify + sample colours
    allv = [v.co for o in obs for v in o.data.vertices]
    YMIN, YMAX = min(v.y for v in allv), max(v.y for v in allv)
    obox = {}
    for o in obs:
        vs = [v.co for v in o.data.vertices]
        lo = Vector((min(v.x for v in vs), min(v.y for v in vs), min(v.z for v in vs)))
        hi = Vector((max(v.x for v in vs), max(v.y for v in vs), max(v.z for v in vs)))
        obox[o.name] = (lo, hi)
    cells = {c: {} for c in range(6)}       # class -> {quant key: (col, rough, metal, weight)}
    face_cls = {}
    stats = {}
    decal_slots = {}
    for o in obs:
        me = o.data
        n = len(me.polygons)
        mi = np.empty(n, dtype=np.int32); me.polygons.foreach_get("material_index", mi)
        area = np.empty(n, dtype=np.float32); me.polygons.foreach_get("area", area)
        ls = np.empty(n, dtype=np.int32); me.polygons.foreach_get("loop_start", ls)
        uvs = None
        if me.uv_layers:
            uvl = me.uv_layers.active or me.uv_layers[0]
            uvs = np.empty(len(me.loops) * 2, dtype=np.float32); uvl.data.foreach_get("uv", uvs); uvs = uvs.reshape(-1, 2)
            lt0 = np.empty(n, dtype=np.int32); me.polygons.foreach_get("loop_total", lt0)
            fuv = np.add.reduceat(uvs, ls, axis=0) / lt0[:, None]     # per-face UV centroid
        fc = np.zeros(n, dtype=np.int32); fk = [None] * 0
        keys_per_slot = {}
        for s in set(mi.tolist()):
            m = me.materials[s] if s < len(me.materials) else None
            p = mat_props(m)
            key = (o.name + " | " + (m.name if m else "none")).lower()
            c = classify(key, p, cfg)
            if c == 1:   # glass at the nose / tail, small, below the window line = lamp lens
                lo, hi = obox[o.name]; cc = (lo + hi) / 2; dd = hi - lo
                if (cc.y - YMIN < 0.4 or YMAX - cc.y < 0.4) and 0.3 < cc.z < 1.15 and max(dd.x, dd.y) < 0.95:
                    c = 4
            sel = mi == s
            col = np.array(p["col"], dtype=np.float32)
            if p["img"] is not None and uvs is not None:
                px = img_px(p["img"])
                if px is not None:
                    h, w = px.shape[:2]
                    uv = fuv[sel]
                    xi = (np.mod(uv[:, 0], 1.0) * (w - 1)).astype(np.int32)
                    yi = (np.mod(uv[:, 1], 1.0) * (h - 1)).astype(np.int32)
                    samp = px[yi, xi, :3]
                    wgt = area[sel] + 1e-9
                    amean = float((px[yi, xi, 3] * wgt).sum() / wgt.sum())
                    if p.get("alpha_linked") and amean < 0.75 and c != 1:
                        decal_slots.setdefault(o.name, []).append(s)
                        print("DECAL drop", key, round(amean, 2), int(sel.sum()))
                    col = (samp * wgt[:, None]).sum(0) / wgt.sum()
                    if p["img"].colorspace_settings.name != "sRGB":
                        col = np.array([srgb(x) for x in col])
            for rx, rgb in cfg.get("colour", []):
                if re.search(rx, key):
                    col = np.array(rgb, dtype=np.float32)
            if re.search(r"plate|licen", key):
                col = np.array((0.8, 0.8, 0.78), dtype=np.float32)
            rough = p["rough"] if p["rough"] is not None else DEF[c][0]
            metal = p["metal"] if p["metal"] is not None else DEF[c][1]
            if c == 2:
                col = np.minimum(col, 0.12); metal = 0.0; rough = max(rough, 0.75)
            if c == 0:
                rough = min(rough, 0.35)
            qk = tuple(np.round(np.append(col, [rough, metal]) * 24).astype(int).tolist())
            w = float(area[sel].sum())
            if qk in cells[c]:
                cc = cells[c][qk]; cells[c][qk] = (cc[0], cc[1], cc[2], cc[3] + w)
            else:
                cells[c][qk] = (tuple(float(x) for x in col), float(rough), float(metal), w)
            keys_per_slot[s] = (c, qk)
            if os.environ.get("VEHDBG2"):
                lo, hi = obox[o.name]; cc = (lo + hi) / 2; dd = hi - lo
                if (cc.y - YMIN < 0.45 or YMAX - cc.y < 0.45) and 0.3 < cc.z < 1.3:
                    print("END %-50s cls %-13s col %s rough %.2f trans %.2f c %s d %s" % (key[:50], CLS[c], tuple(round(float(x), 2) for x in col), rough, p["trans"], tuple(round(x, 2) for x in cc), tuple(round(x, 2) for x in dd)))
            if os.environ.get("VEHDBG"):
                print("SLOT %-60s cls %-14s col %s area %.3f faces %d" % (key[:60], CLS[c], tuple(round(float(x), 2) for x in col), w, int(sel.sum())))
            stats.setdefault(CLS[c], 0); stats[CLS[c]] += int(sel.sum())
        face_cls[o.name] = keys_per_slot
    print("CLASS faces", stats)
    # ---------------------------------------------------------------- repaint body
    for c in (0, 5):
        top = sorted(cells[c].values(), key=lambda v: -v[3])[:6]
        print("TOPCELLS", CLS[c], [(tuple(round(x, 2) for x in v[0]), round(v[1], 2), round(v[2], 2), round(v[3], 2)) for v in top])
    if cfg.get("derive"):
        for c, key, col, rough, metal in D.cells(cfg):
            cells[c][("x", key)] = (tuple(float(x) for x in col), float(rough), float(metal), 1e4)
    if cfg.get("paint") and cells[0]:
        dom = max(cells[0].values(), key=lambda v: v[3])
        for k, v in list(cells[0].items()):
            if cfg.get("paint_all") or sum((a - b) ** 2 for a, b in zip(v[0], dom[0])) ** 0.5 < 0.18:
                cells[0][k] = (tuple(srgb(x) for x in cfg["paint"]), v[1], v[2], v[3])
    # ---------------------------------------------------------------- palettes (8x8 cells of 32 px)
    G, CP = 8, 32
    cell_uv = {}
    mats = []
    for c in range(6):
        items = sorted(cells[c].items(), key=lambda kv: -kv[1][3])
        if len(items) > G * G:
            print("WARN class %s has %d cells, merging tail" % (CLS[c], len(items)))
        col_img = np.zeros((G * CP, G * CP, 4), dtype=np.float32); col_img[..., 3] = 1
        orm_img = np.zeros((G * CP, G * CP, 4), dtype=np.float32); orm_img[..., 3] = 1
        cols = []
        for idx, (k, v) in enumerate(items):
            if idx >= G * G:      # map onto the nearest existing cell
                best = min(range(G * G), key=lambda j: sum((a - b) ** 2 for a, b in zip(cols[j][0], v[0])))
                cell_uv[(c, k)] = cell_uv[(c, items[best][0])]
                continue
            cx, cy = idx % G, idx // G
            col_img[cy * CP:(cy + 1) * CP, cx * CP:(cx + 1) * CP, :3] = v[0]
            orm_img[cy * CP:(cy + 1) * CP, cx * CP:(cx + 1) * CP, :3] = (1.0, v[1], v[2])
            cell_uv[(c, k)] = ((cx + 0.5) / G, (cy + 0.5) / G)
            cols.append(v)
        m = bpy.data.materials.new(CLS[c])
        try:
            m.use_nodes = True
        except Exception:
            pass
        nt = m.node_tree; b = nt.nodes.get("Principled BSDF")
        if c == 1:
            b.inputs["Base Color"].default_value = (0.02, 0.025, 0.03, 1)
            b.inputs["Roughness"].default_value = 0.04
            b.inputs["Alpha"].default_value = 0.35
            try:
                m.surface_render_method = "BLENDED"
            except Exception:
                pass
        else:
            ci = bpy.data.images.new("%s_pal" % CLS[c], G * CP, G * CP, alpha=False)
            ci.pixels.foreach_set(col_img.ravel()); ci.update(); ci.pack()
            oi = bpy.data.images.new("%s_orm" % CLS[c], G * CP, G * CP, alpha=False)
            oi.colorspace_settings.name = "Non-Color"
            oi.pixels.foreach_set(orm_img.ravel()); oi.update(); oi.pack()
            tn = nt.nodes.new("ShaderNodeTexImage"); tn.image = ci; tn.interpolation = "Closest"
            nt.links.new(tn.outputs["Color"], b.inputs["Base Color"])
            on = nt.nodes.new("ShaderNodeTexImage"); on.image = oi; on.interpolation = "Closest"
            sp = nt.nodes.new("ShaderNodeSeparateColor")
            nt.links.new(on.outputs["Color"], sp.inputs["Color"])
            nt.links.new(sp.outputs["Green"], b.inputs["Roughness"])
            nt.links.new(sp.outputs["Blue"], b.inputs["Metallic"])
            if c == 4:
                nt.links.new(tn.outputs["Color"], b.inputs["Emission Color"])
                b.inputs["Emission Strength"].default_value = 0.6
            if c == 0:
                try:
                    b.inputs["Coat Weight"].default_value = 1.0; b.inputs["Coat Roughness"].default_value = 0.03
                except Exception:
                    pass
        mats.append(m)
    for o in obs:
        if o.name in decal_slots:
            bm = bmesh.new(); bm.from_mesh(o.data)
            bad = set(decal_slots[o.name])
            bmesh.ops.delete(bm, geom=[f for f in bm.faces if f.material_index in bad], context="FACES")
            bm.to_mesh(o.data); bm.free()
    obs = [o for o in obs if len(o.data.polygons)]
    # ---------------------------------------------------------------- reassign faces + UVs
    for o in obs:
        me = o.data
        n = len(me.polygons)
        mi = np.empty(n, dtype=np.int32); me.polygons.foreach_get("material_index", mi)
        lt = np.empty(n, dtype=np.int32); me.polygons.foreach_get("loop_total", lt)
        kps = face_cls[o.name]
        newmi = np.zeros(n, dtype=np.int32); fu = np.zeros((n, 2), dtype=np.float32)
        for s, (c, qk) in kps.items():
            sel = mi == s
            newmi[sel] = c; fu[sel] = cell_uv[(c, qk)]
        while me.uv_layers:
            me.uv_layers.remove(me.uv_layers[0])
        while me.color_attributes:
            me.color_attributes.remove(me.color_attributes[0])
        uvl = me.uv_layers.new(name="UVMap")
        uvl.data.foreach_set("uv", np.repeat(fu, lt, axis=0).ravel())
        me.materials.clear()
        for m in mats:
            me.materials.append(m)
        me.polygons.foreach_set("material_index", newmi)
        me.update()
    dbg("after reassign", obs)
    # ---------------------------------------------------------------- orient / scale / ground every part (final frame: nose +X, z up)
    rot = {"-y": 90, "+y": -90, "+x": 0, "-x": 180}[cfg["front"]]
    R = Matrix.Rotation(math.radians(rot), 4, "Z")
    for o in obs:
        o.data.transform(R)
    allv = np.concatenate([np.array([v.co[:] for v in o.data.vertices]) for o in obs])
    scl = cfg.get("length", tgt[0]) / (allv[:, 0].max() - allv[:, 0].min())
    off = Vector((-(allv[:, 0].max() + allv[:, 0].min()) / 2 * scl, -(allv[:, 1].max() + allv[:, 1].min()) / 2 * scl, -allv[:, 2].min() * scl))
    for o in obs:
        o.data.transform(Matrix.Translation(off) @ Matrix.Diagonal((scl, scl, scl, 1)))
        o.data.update()
    if os.environ.get("VEHSTOP"):
        for o in list(bpy.data.objects):
            o.select_set(o in obs)
        bpy.ops.export_scene.gltf(filepath=os.environ["VEHSTOP"], export_format="GLB", use_selection=True,
                                  export_image_format="NONE", export_draco_mesh_compression_enable=False)
        return None
    if cfg.get("derive"):
        obs = DERIVE[cfg["derive"]](obs, mats, cell_uv, cfg)
        dbg("after derive", obs)
    # ---------------------------------------------------------------- area-weighted decimation
    tris = {o.name: L.tri_count(o) for o in obs}
    areas = {o.name: max(1e-4, sum(p.area for p in o.data.polygons)) for o in obs}
    total = sum(tris.values())
    budget = cfg.get("budget", 145000)
    print("TRIS before decimate", total)
    if total > budget:
        lo, hi = 0.0, 1e9
        for _ in range(60):
            k = (lo + hi) / 2
            s = sum(min(tris[n], max(min(tris[n], 24), k * areas[n] ** 0.8)) for n in tris)
            if s > budget:
                hi = k
            else:
                lo = k
        k = lo
        for o in obs:
            t = tris[o.name]
            want = min(t, max(min(t, 24), k * areas[o.name] ** 0.8))
            if want < t * 0.97 and t > 40:
                md = o.modifiers.new("dec", "DECIMATE"); md.ratio = max(0.002, want / t); md.use_collapse_triangulate = True
                L.apply_mods(o)
    dbg("after decimate", obs)
    ob = L.join(obs, "SM_Prop_" + name)
    t2 = L.tri_count(ob)
    if t2 > budget:
        md = ob.modifiers.new("dec2", "DECIMATE"); md.ratio = budget / t2 * 0.98; md.use_collapse_triangulate = True
        L.apply_mods(ob); L.purge_loose(ob)
        print("second decimate", t2, "->", L.tri_count(ob))
    dbg("after join", [ob])
    me = ob.data
    try:
        if me.has_custom_normals:
            me.free_normals_split() if hasattr(me, "free_normals_split") else None
    except Exception:
        pass
    try:
        bpy.ops.object.select_all(action="DESELECT"); ob.select_set(True); bpy.context.view_layer.objects.active = ob
        bpy.ops.mesh.customdata_custom_splitnormals_clear()
    except Exception as e:
        print("normals clear", e)
    L.smooth(ob, 32)
    # ---------------------------------------------------------------- already oriented / scaled; re-ground (decimation can move the lowest vertex)
    L.ground(ob)
    dbg("after ground", [ob])
    note = "BlenderKit model re-exported; nose +X; per-part colours kept as palette textures (Closest filtering suggested); " \
           "badges/emblems/plates removed or blanked; interior seats removed; scale x%.3f" % scl + cfg.get("note_extra", "")
    out = L.finish(name, [ob], source="bk:" + cfg["id"], licence="BlenderKit Royalty Free", author=cfg["author"],
                   notes=note, uv=False, tri_budget=150000)
    return out


L_PROPS = {}


def load_props():
    g = {}
    exec(open("/mnt/c/Users/confido_employee/ue_scripts/maps/kit/kit_props.py").read(), g)
    L_PROPS.update(g["PROPS"])


if __name__ == "__main__":
    load_props()
    for nm in sys.argv[sys.argv.index("--") + 1:]:
        build(nm)
