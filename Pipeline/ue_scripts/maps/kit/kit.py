# W14 KIT placement API (MAPS_CONTRACT section 4). Import in ue-py / ue-py-gpu scripts:
#     import sys; sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/kit"); import kit
#     acts = kit.place_building({"type": "B", "bays": 4, "storeys": 4, "origin": [10, -20, 0], "yaw": 90,
#                                "colour": "ochre", "weathering": 1, "roof": "gable", "seed": 3, "label": "Sq_B01"},
#                               "Town/Square/South")
#     kit.place_prop("bench", [12.0, -4.0, 0.0], 90, "Town/Props")
#     cat = kit.catalog()     # buildings (footprints, heights, anchors), props (sizes), materials, colours
#     kit.clear_folder("Town/Square")   # remove what an earlier run placed under that outliner folder (re-run safe)
# Frame: building-local x runs along the FRONT facade from the origin corner, y into the depth, front faces -y.
# World = origin + Rz(yaw) * local, metres; yaw 90 -> facade along world +Y facing world +X. See kit_layout.py.
# Every piece (bay module, roof piece, slab, tower part) is its own StaticMeshActor (destructible one at a time).
# Pieces whose real module is not in kit_manifest.json yet are spawned as blockout boxes (same size / transform),
# so placement scripts never change when the real modules arrive: just re-run them.
import importlib, json, math, os, sys
import unreal

HERE = "C:/Users/confido_employee/ue_scripts/maps/kit"
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import kit_layout as KL
import kitlib as K
importlib.reload(KL)

MANIFEST = HERE + "/kit_manifest.json"
CUBE = "/Engine/BasicShapes/Cube"
CYL = "/Engine/BasicShapes/Cylinder"
CONE = "/Engine/BasicShapes/Cone"
BLOCK_MI = K.KIT + "/Blockout/MI_KitBlock_%s"
BLOCK_NAMES = {"render": "Plaster", "stone": "Stone", "slate": "Slate", "tile": "RoofTile", "concrete": "Concrete",
               "copper": "CopperMetal", "metal": "Metal", "glass": "Glass", "wood": "Wood", "brick": "Brick",
               "asphalt": "Asphalt", "fabric": "Fabric", "plastic": "Plastic", "rubber": "Rubber"}
_man = {"t": None, "d": None}
_seq = {"n": 0}


def _warn(m):
    unreal.log_warning("KIT %s" % m)


def manifest():
    try:
        t = os.path.getmtime(MANIFEST)
    except OSError:
        return {"modules": {}, "props": {}, "materials": {}}
    if _man["t"] != t:
        _man["d"] = json.load(open(MANIFEST)); _man["t"] = t
    return _man["d"]


def _block_mi(mat):
    return K.load(BLOCK_MI % BLOCK_NAMES.get(mat, "Plaster"))


# ---------------------------------------------------------------------------------------------------- modules
def _resolve_module(key, size):
    """real module for a layout key -> (mesh, scale xyz, entry) or None (blockout). Exact key first, else the nearest
    module of the same family/kind (scaled to the piece size; scale stays within +-25 %)."""
    mods = manifest().get("modules", {})
    e = mods.get(key)
    if e is None:
        parts = key.split("/")
        if len(parts) >= 3:
            pre = "/".join(parts[:-1]) + "/"
            best = None
            for k, v in mods.items():
                if not k.startswith(pre):
                    continue
                d = sum(abs(v["size"][i] - size[i]) / max(size[i], 0.1) for i in range(3))
                if best is None or d < best[0]:
                    best = (d, v)
            if best and best[0] < 0.5:
                e = best[1]
        else:
            e = None
    if e is None:
        return None
    m = K.load(e["mesh"])
    if m is None:
        return None
    sz = e["size"]
    sc = [size[i] / sz[i] if sz[i] > 1e-6 else 1.0 for i in range(3)]
    if e.get("fixed_depth", True):
        sc[1] = 1.0 if abs(size[1] - sz[1]) < 0.05 else sc[1]
    return m, sc, e


TRIMS = ("white", "white", "green", "oxblood", "grey")
SHUTTERS = ("green", "blue", "grey", "oxblood")


def _choices(spec, b):
    """per-building seeded look choices (trim colour, shutter colour, shutters on / off); spec keys override"""
    seed = int(spec.get("seed", 1))
    h = (seed * 2654435761 + sum(ord(c) for c in b.type)) & 0xFFFFFFFF
    trim = spec.get("trim") or ("grey" if b.family in ("precast", "modern") else ("white" if b.family == "civic" else TRIMS[h % len(TRIMS)]))
    shut_col = SHUTTERS[(h >> 8) % len(SHUTTERS)]
    if "shutters" in spec:
        shut = bool(spec["shutters"])
    else:
        shut = b.family == "town" and b.type not in ("C",) and ((h >> 16) % 10) < 6
    return {"trim": trim, "shutter": shut_col, "shutters": shut}


def _mat(keys):
    mats = manifest().get("materials", {})
    p = next((mats[c] for c in keys if c in mats), None)
    return K.load(p) if p else None


def _materials_for(entry, spec, ch=None):
    """material instances for a real module's slots, from the colour set / weathering / trim of the spec"""
    colour = spec.get("colour") or "cream"
    w = int(max(0, min(2, spec.get("weathering", 1))))
    out = []
    for slot in entry.get("slots", []):
        if slot == "Frame" and ch:
            cands = ["Frame/%s" % ch["trim"], "Frame"]
        else:
            cands = ["%s/%s/%d" % (slot, colour, w), "%s/%s" % (slot, colour), "%s/%d" % (slot, w), slot]
        out.append(_mat(cands))
    return out


def _child_mats(c, spec, b, ch):
    w = int(max(0, min(2, spec.get("weathering", 1))))
    colour = spec.get("colour") or "cream"
    kind, mesh = c["kind"], c["mesh"]
    if kind == "glass":
        if mesh == "glass_shop":
            keys = ["Glass/shop", "Glass"]
        elif b.family in ("precast", "modern"):
            keys = ["Glass/office", "Glass"]
        else:
            keys = ["Glass"]
    elif kind == "shutter":
        keys = ["Roller"] if mesh == "roller_shutter" else ["Shutter/%s" % ch["shutter"], "Shutter"]
    elif kind == "door":
        keys = ["Door"]
    elif kind == "balcony":
        keys = ["Stone/%d" % w, "Stone"]
    elif kind == "railing":
        keys = ["Metal"]
    elif kind == "sign":
        keys = ["Sign"]
    elif kind == "canopy":
        keys = ["Precast/%s/%d" % (colour, w), "Precast/%d" % w, "Precast"]
    else:
        keys = [kind]
    return [_mat(keys)]


def _spawn_children(entry, p, sc, origin, yaw, spec, b, ch, base_label, fold, tags):
    """glass panes, shutters, doors, balconies, signs ... of one placed module (separate actors, destructible one by one)"""
    kids = manifest().get("children", {})
    acts = []
    ex, ey, ez = p["ex"], p["ey"], p["ez"]
    for j, c in enumerate(entry.get("children", [])):
        opt = c.get("optional")
        if opt == "shutters" and not ch["shutters"]:
            continue
        if opt == "signs" and spec.get("signs") is False:
            continue
        km = kids.get(c["mesh"])
        if km is None:
            continue
        mesh = K.load(km["mesh"])
        if mesh is None:
            continue
        o = [c["o"][i] * sc[i] for i in range(3)]
        sz = [c["size"][i] * sc[i] for i in range(3)]
        ms = km["size"]
        if c.get("plane") == "xy":
            # pane lying in the module's x-y plane (dormer glass in a roof panel): thin axis along the module's z
            gx, gz = ex, ey
            gy = [-ez[0], -ez[1], -ez[2]]
            o[2] += sz[2]
            scale = [sz[0] / ms[0], sz[2] / ms[1], sz[1] / ms[2]]
        else:
            gx, gz = ex, ez
            scale = [sz[i] / ms[i] for i in range(3)]
        pl = [p["o"][k] + ex[k] * o[0] + ey[k] * o[1] + ez[k] * o[2] for k in range(3)]
        loc, rot = K.world_xf(origin, yaw, pl, gx, gz)
        nm = "%s_%s%d" % (base_label, c["kind"], j)
        a = K.spawn_mesh(mesh, loc, rot, scale, nm, fold, tags + ["BRKitChild=%s" % c["kind"]], _child_mats(c, spec, b, ch))
        if a is not None:
            acts.append(a)
    return acts


# ---------------------------------------------------------------------------------------------------- buildings
def _default_colour(spec, b):
    if spec.get("colour"):
        return spec["colour"]
    pal = list(KL.PRECAST_COLOURS) if b.family == "precast" else list(KL.COLOURS)
    return pal[(int(spec.get("seed", 1)) * 2654435761) % len(pal)]


def place_building(spec, folder):
    """Place one building as separate StaticMeshActors in the current editor level. Returns the list of actors."""
    spec = dict(spec)
    b, pieces = KL.layout(spec, warn=_warn)
    spec["colour"] = _default_colour(spec, b)
    origin = [float(c) for c in spec.get("origin", [0, 0, 0])]
    yaw = float(spec.get("yaw", 0.0))
    _seq["n"] += 1
    label = spec.get("label") or "%s_%03d" % (b.type, _seq["n"])
    fold = "%s/%s" % (folder.rstrip("/"), label) if folder else label
    cube = K.load(CUBE)
    acts = []
    nreal = nkids = 0
    ch = _choices(spec, b)
    for i, p in enumerate(pieces):
        size = p["size"]
        tags = ["BRKit", "BRKitB=%s" % label, "BRKitRole=%s" % p["role"], "BRKitMod=%s" % p["module"]]
        if p.get("walkable"):
            tags.append("BRKitWalkable")
        nm = "%s_%s_%s%s%s_%d_%s" % (label, p["role"], p.get("facade", p.get("kind", "")),
                                    ("_s%d" % p["storey"]) if "storey" in p else "", ("_b%d" % p["bay"]) if "bay" in p else "",
                                    i, BLOCK_NAMES.get(p["mat"], "Plaster").lower())
        r = _resolve_module(p["module"], size)
        if r is not None:
            mesh, sc, entry = r
            loc, rot = K.world_xf(origin, yaw, p["o"], p["ex"], p["ez"])
            a = K.spawn_mesh(mesh, loc, rot, sc, nm, fold, tags + ["BRKitReal"], _materials_for(entry, spec, ch))
            nreal += 1
            if a is not None and entry.get("children"):
                kids = _spawn_children(entry, p, sc, origin, yaw, spec, b, ch, nm, fold, tags + ["BRKitReal"])
                acts += kids
                nkids += len(kids)
        else:
            # blockout: engine cube (centred pivot, 1 m) scaled to the piece box
            ex, ey, ez = p["ex"], p["ey"], p["ez"]
            c = [p["o"][k] + ex[k] * size[0] / 2 + ey[k] * size[1] / 2 + ez[k] * size[2] / 2 for k in range(3)]
            loc, rot = K.world_xf(origin, yaw, c, ex, ez)
            mesh = cube
            sc = [size[0], size[1], size[2]]
            if p["role"] == "spire":
                mesh = K.load(CONE)
            a = K.spawn_mesh(mesh, loc, rot, sc, nm, fold, tags + ["BRKitBlockout"], [_block_mi(p["mat"])])
        if a is not None:
            acts.append(a)
    unreal.log("KIT place_building %s type %s bays %d storeys %d at %s yaw %.1f: %d actors (%d real modules, %d children, %d blockout)"
               % (label, b.type, b.bays, b.storeys, origin, yaw, len(acts), nreal, nkids, len(acts) - nreal - nkids))
    return acts


def building_info(spec):
    """footprint (world metres, 4 corners), height, anchors in world metres for a spec (nothing is spawned)"""
    b, _ = KL.layout(spec, warn=_warn)
    origin = [float(c) for c in spec.get("origin", [0, 0, 0])]
    yaw = float(spec.get("yaw", 0.0))
    x0, y0, x1, y1 = b.footprint()
    corners = [KL.to_world(origin, yaw, (x, y, 0)) for (x, y) in ((x0, y0), (x1, y0), (x1, y1), (x0, y1))]
    anchors = {}
    for k, v in b.anchors.items():
        if v and isinstance(v[0], list):
            anchors[k] = [list(KL.to_world(origin, yaw, q)) for q in v]
        else:
            anchors[k] = list(KL.to_world(origin, yaw, v))
    return {"type": b.type, "width": b.W, "depth": b.D, "eaves": b.eaves, "height": b.height(), "footprint": corners,
            "anchors": anchors, "front_normal": list(KL.rot_vec(yaw, (0, -1, 0)))}


# ---------------------------------------------------------------------------------------------------- props
# lamp lights (opt-in: place_prop(..., light=True)): offset in the placed frame (m; length x, front -y, z up), kind, lumens,
# colour, attenuation radius (m), spot (inner, outer) cone deg + pitch (down) deg. Separate Point/SpotLight actor attached to
# the prop, tags BRKit, BRKitLamp=<prop>; movable, shadowed. Toggle them for day / night (or leave them to the map's lighting).
LAMP_LIGHTS = {
    "lamp_post": ("point", (0.0, 0.0, 3.74), 2200.0, (1.0, 0.74, 0.47), 16.0, None),
    "lantern_wall": ("point", (0.0, -0.49, 0.50), 900.0, (1.0, 0.72, 0.45), 9.0, None),
    "lamp_led": ("spot", (0.0, -0.86, 7.80), 9000.0, (1.0, 0.93, 0.84), 26.0, (35.0, 68.0, 90.0)),
    "floodlight_mast": ("spot", (0.0, -0.45, 14.3), 60000.0, (0.95, 0.97, 1.0), 70.0, (20.0, 45.0, 55.0)),
}


def _lamp_light(prop_actor, name, xyz_m, yaw, folder, s):
    d = LAMP_LIGHTS.get(name)
    if d is None or prop_actor is None:
        return None
    kind, off, lm, col, rad, spot = d
    c, sn = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
    ox, oy, oz = off[0] * s, off[1] * s, off[2] * s
    loc = unreal.Vector((xyz_m[0] + c * ox - sn * oy) * 100.0, (xyz_m[1] + sn * ox + c * oy) * 100.0, (xyz_m[2] + oz) * 100.0)
    sub = K.actor_sub()
    if kind == "spot":
        # aim: down by spot[2] deg, toward the placed frame's -y (the lamp's front) when not straight down
        rot = unreal.Rotator(0.0, -float(spot[2]), float(yaw) - 90.0)
        a = sub.spawn_actor_from_class(unreal.SpotLight, loc, rot)
        lc = a.get_component_by_class(unreal.SpotLightComponent)
        lc.set_editor_property("inner_cone_angle", float(spot[0]))
        lc.set_editor_property("outer_cone_angle", float(spot[1]))
    else:
        a = sub.spawn_actor_from_class(unreal.PointLight, loc, unreal.Rotator(0, 0, 0))
        lc = a.get_component_by_class(unreal.PointLightComponent)
    lc.set_mobility(unreal.ComponentMobility.MOVABLE)
    lc.set_editor_property("intensity_units", unreal.LightUnits.LUMENS)
    lc.set_editor_property("intensity", float(lm))
    lc.set_light_color(unreal.LinearColor(col[0], col[1], col[2], 1.0))
    lc.set_editor_property("attenuation_radius", rad * 100.0)
    lc.set_editor_property("source_radius", 6.0)
    a.set_actor_label(prop_actor.get_actor_label() + "_Light")
    a.set_folder_path(folder)
    a.tags = [unreal.Name("BRKit"), unreal.Name("BRKitLamp=%s" % name)]
    a.attach_to_actor(prop_actor, "", unreal.AttachmentRule.KEEP_WORLD, unreal.AttachmentRule.KEEP_WORLD,
                      unreal.AttachmentRule.KEEP_WORLD, False)
    return a


def place_prop(name, xyz_m, yaw, folder, scale=1, light=False):
    """Place one shared prop (kit catalog name) with its pivot (bottom centre) at xyz_m (metres), yaw in degrees.
    light=True also spawns the lamp's Point/SpotLight (LAMP_LIGHTS props only), attached to the prop."""
    props = manifest().get("props", {})
    e = props.get(name)
    if e is None:
        _warn("unknown prop %r" % name); return None
    s = float(scale)
    loc = unreal.Vector(xyz_m[0] * 100.0, xyz_m[1] * 100.0, xyz_m[2] * 100.0)
    rot = unreal.Rotator(0.0, 0.0, float(yaw))
    _seq["n"] += 1
    label = "%s_%04d" % (name, _seq["n"])
    tags = ["BRKit", "BRKitProp=%s" % name]
    mesh = K.load(e["mesh"]) if e.get("mesh") else None
    if mesh is not None:
        rot = unreal.Rotator(0.0, 0.0, float(yaw) + float(e.get("yaw_offset", 0.0)))
        a = K.spawn_mesh(mesh, loc, rot, (s, s, s), label, folder, tags + ["BRKitReal"])
        if a is not None and e.get("mobility") == "movable":
            a.static_mesh_component.set_mobility(unreal.ComponentMobility.MOVABLE)
        if light and a is not None:
            _lamp_light(a, name, xyz_m, float(yaw), folder, s)
        return a
    sx, sy, sz = e["size"]
    loc.z += sz * 50.0 * s
    a = K.spawn_mesh(K.load(CUBE), loc, rot, (sx * s, sy * s, sz * s), label + "_" + BLOCK_NAMES.get(e.get("mat", "metal"), "Metal").lower(),
                     folder, tags + ["BRKitBlockout"], [_block_mi(e.get("mat", "metal"))])
    return a


# ---------------------------------------------------------------------------------------------------- catalog
def catalog():
    m = manifest()
    return {"buildings": KL.catalog_buildings(), "props": {k: {kk: v.get(kk) for kk in ("size", "desc", "mesh", "mat")}
                                                         for k, v in m.get("props", {}).items()},
            "materials": m.get("materials", {}), "colours": dict(KL.COLOURS, **KL.PRECAST_COLOURS),
            "modules": len(m.get("modules", {})), "version": m.get("version")}


def clear_folder(folder):
    """destroy every actor under an outliner folder (re-run placement safely). Returns the count."""
    n = 0
    sub = K.actor_sub()
    for a in K.actors_in_folder(folder):
        if sub.destroy_actor(a):
            n += 1
    unreal.log("KIT clear_folder %s: %d actors" % (folder, n))
    return n
