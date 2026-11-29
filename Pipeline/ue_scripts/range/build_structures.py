# Builds /Game/Maps/Range_Structures.umap from ue/structures.json (convert.py) + the imported dump meshes
# (import_dump.py). Run: ue-py build_structures.py      (env BR_NO_SAVE=1: dry run)
import json, math, os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/range")
import importlib, brlib
importlib.reload(brlib)
from brlib import *

HERE = "C:/Users/confido_employee/ue_scripts/range"
MAP = "/Game/Maps/Range_Structures"
D = json.load(open(HERE + "/ue/structures.json"))
MATS = json.load(open(HERE + "/dump/materials.json"))
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
stats = {}


def cnt(k, n=1):
    stats[k] = stats.get(k, 0) + n


# ------------------------------------------------------------------------------------------------ role materials
_role_mi = {}


def role_mi(role, mesh_center=None):
    info = MATS.get(role)
    if info is None:
        return None
    key = role
    if info.get("class") == "split":
        mode = info["mode"]
        # target_frame.gdshader modes: 0 enamel steel, 1 weld (enamel), 2 rebar rust, 3 board paint, 4 wood stake
        P = {0: ("MI_BR_TargetFrame_Enamel", [srgb2lin(c) for c in (0.30, 0.37, 0.27)], 0.6, 0.0),
             1: ("MI_BR_TargetFrame_Enamel", [srgb2lin(c) for c in (0.30, 0.37, 0.27)], 0.6, 0.0),
             2: ("MI_BR_TargetFrame_Rebar", [0.09, 0.042, 0.018], 0.85, 0.2),
             3: ("MI_BR_TargetFrame_Board", [srgb2lin(c) for c in (0.82, 0.81, 0.77)], 0.8, 0.0),
             4: ("MI_BR_TargetFrame_Wood", [0.17, 0.145, 0.115], 0.85, 0.0)}[mode]
        if P[0] not in _role_mi:
            _role_mi[P[0]] = make_mi(P[0], M_PBR, {"Roughness": P[2], "Metallic": P[3]}, {"BaseTint": P[1] + [1]})
        return _role_mi[P[0]]
    sh = os.path.basename(info.get("shader", ""))
    params = info.get("params", {})
    if sh == "steel_plate.gdshader":
        key = "MI_BR_SteelPaint"
        if key not in _role_mi:
            _role_mi[key] = make_mi(key, M_PBR, {"Roughness": 0.6, "Metallic": 0.0}, {"BaseTint": [srgb2lin(c) for c in (0.86, 0.86, 0.83)] + [1]})
        return _role_mi[key]
    if sh == "paper_target.gdshader":
        ps = params.get("paper_size")
        size = float(ps[0]) if isinstance(ps, list) else (0.6 if role.endswith("20") else 1.0)
        key = "MI_BR_Paper_%03d" % int(round(size * 100))
        if key not in _role_mi:
            t = load("/Game/Range/Content/Textures/T_BR_Paper_%03d" % int(round(size * 100)))
            _role_mi[key] = make_mi(key, M_PBR, {"UseBaseTex": 1, "UVScale": 1.0 / size, "Roughness": 0.95, "Metallic": 0}, {"BaseTint": [1, 1, 1, 1]},
                                    {"BaseColorTex": t}, two_sided=True)
        return _role_mi[key]
    if sh == "flag.gdshader":
        sock = bool(params.get("is_sock", False))
        red = (not sock) and mesh_center is not None and mesh_center.y < -1700 and -300 < mesh_center.x < 400
        key = "MI_BR_Sock" if sock else ("MI_BR_FlagRed" if red else "MI_BR_Flag")
        if key not in _role_mi:
            t = load("/Game/Range/Content/Textures/T_" + key[3:])
            _role_mi[key] = make_mi(key, M_PBR, {"UseBaseTex": 1, "Roughness": 0.85, "Metallic": 0}, {"BaseTint": [1, 1, 1, 1]},
                                    {"BaseColorTex": t}, two_sided=True, shading=unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
        return _role_mi[key]
    if info.get("class") in ("StandardMaterial3D", "ORMMaterial3D"):
        if role in _role_mi:
            return _role_mi[role]
        a = info.get("albedo", [1, 1, 1, 1])
        alb = load_t = tex_for_res(info.get("albedo_tex"))
        arm = tex_for_res(info.get("rough_tex") or info.get("ao_tex"))
        nrm = tex_for_res(info.get("normal_tex"))
        sc = {"UseBaseTex": 1 if alb else 0, "UseARM": 1 if arm else 0, "Roughness": info.get("rough", 1.0), "Metallic": info.get("metal", 0.0),
              "NormalStrength": 1 if nrm else 0}
        if info.get("triplanar"):
            sc["UVScale"] = float(info.get("uv1_scale", [1])[0])
        blend = None
        if info.get("transparency", 0) in (1, 2, 3):
            blend = unreal.BlendMode.BLEND_TRANSLUCENT if info.get("transparency") == 1 else unreal.BlendMode.BLEND_MASKED
            sc["UseAlpha"] = 1
            if not alb:
                sc["Opacity"] = a[3]
        name = safe("MI_BR_role_%s" % role)
        _role_mi[role] = make_mi(name, M_PBR, sc, {"BaseTint": [srgb2lin(a[0]), srgb2lin(a[1]), srgb2lin(a[2]), 1]},
                                 {"BaseColorTex": alb, "ARMTex": arm, "NormalTex": nrm}, blend, info.get("cull", 0) == 2)
        if not alb and info.get("albedo_tex"):
            L("BRSTRUCT WARN role %s texture not found %s" % (role, info.get("albedo_tex")))
        return _role_mi[role]
    L("BRSTRUCT WARN unhandled role %s (%s)" % (role, sh))
    return None


# ------------------------------------------------------------------------------------------------ level
if eal.does_asset_exist(MAP):
    eal.delete_asset(MAP)
world = unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
YAW90 = unreal.Transform(unreal.Vector(0, 0, 0), unreal.Rotator(0, 0, 90), unreal.Vector(1, 1, 1))


def spawn_mesh(sm, xform, label, folder, mats=None, cull=None):
    a = eas.spawn_actor_from_class(unreal.StaticMeshActor, unreal.Vector(0, 0, 0), unreal.Rotator(0, 0, 0))
    a.static_mesh_component.set_static_mesh(sm)
    a.set_actor_transform(xform, False, False)
    a.set_actor_label(label)
    a.set_folder_path(folder)
    c = a.static_mesh_component
    if mats:
        for i, m in enumerate(mats):
            if m is not None:
                c.set_material(i, m)
    if cull:
        c.set_editor_property("ld_max_draw_distance", cull)
    cnt("actors")
    return a


def bounds_of(actors):
    mn = [1e18] * 3; mx = [-1e18] * 3
    for a in actors:
        o, e = a.get_actor_bounds(False)
        for i, (oo, ee) in enumerate(zip((o.x, o.y, o.z), (e.x, e.y, e.z))):
            mn[i] = min(mn[i], oo - ee); mx[i] = max(mx[i], oo + ee)
    return mn + mx


# --- meshes whose Nanite build renders nothing (verified by offscreen capture): fall back to classic rendering
NO_NANITE = ["/Game/Imported/Range/Models/structures/shed/StaticMeshes/shed_roof"]
for p in NO_NANITE:
    sm = load(p)
    ns = sm.get_editor_property("nanite_settings")
    if ns.get_editor_property("enabled"):
        ns.set_editor_property("enabled", False)
        sm.set_editor_property("nanite_settings", ns)
        eal.save_loaded_asset(sm)
        L("BRSTRUCT nanite off %s" % p)

# --- glb placements (Godot _place / RangeSet put + multi / target sandbags & paper frames / marker posts)
mesh_cache = {}
errs = []
miss_nodes = {}
for i, g in enumerate(D["glb"]):
    f = g["folder"]
    if f not in mesh_cache:
        mesh_cache[f] = list_meshes(f)
        if not mesh_cache[f]:
            L("BRSTRUCT WARN no meshes in %s" % f)
    meshes = mesh_cache[f]
    sel = list(meshes.items())
    if g.get("nodes") and ":" in g["name"]:
        want = {norm(n) for n in g["nodes"]}
        sel = [(n, p) for n, p in meshes.items() if norm(n) in want]
        if len(sel) < len(want):
            miss_nodes[f] = sorted(want - {norm(n) for n, _ in sel})
    xform = ue_transform(g["xf"])
    folder = "Structures/" + g["cat"]
    cull = g["vis"] * 100.0 if g.get("vis") else None
    spawned = []
    for n, p in sel:
        sm = load(p)
        mats = [mi_from_gltf(sm.get_material(k), g.get("alb", 1.0)) for k in range(len(sm.static_materials))]
        spawned.append(spawn_mesh(sm, xform, "%s_%d_%s" % (g["name"].split(":")[0].split(".")[0], i, n), folder, mats, cull))
    cnt("glb_places")
    if g.get("aabb_ue") and spawned:
        b = bounds_of(spawned)
        e = max(abs(x - y) for x, y in zip(b, g["aabb_ue"]))
        errs.append((e, g["name"], g["cat"]))
errs.sort(reverse=True)
L("BRSTRUCT verify glb AABB (UE vs Godot): n=%d max_err=%.2f cm  worst=%s" % (len(errs), errs[0][0] if errs else -1, errs[:6]))
L("BRSTRUCT verify glb AABB: n>2cm=%d" % len([e for e in errs if e[0] > 2.0]))
for f, n in miss_nodes.items():
    L("BRSTRUCT WARN unmatched nodes %s: %s" % (f, n[:10]))

# --- procedural meshes (world-space baked; place at the Godot->UE root transform = yaw 90)
proc_actors = {}
for cat in ("proc_Structures", "proc_Targets", "proc_WindFlags"):
    ms = list_meshes("/Game/Range/Content/Dump/" + cat)
    for n, p in sorted(ms.items()):
        sm = load(p)
        bb = sm.get_bounding_box()
        c_local = (bb.min + bb.max) * 0.5
        c_world = unreal.Vector(-c_local.y, c_local.x, c_local.z)       # yaw 90
        mats = [role_mi(str(s.material_slot_name), c_world) for s in sm.static_materials]
        a = spawn_mesh(sm, YAW90, n, "Structures/" + cat[5:] + "_Procedural", mats)
        proc_actors.setdefault(cat, []).append(a)
        cnt("proc_" + cat)

# --- multimesh instances (target chains): one actor, one HISM per mesh
mm_folder = list_meshes("/Game/Range/Content/Dump/mm_meshes")
groups = {}
for e in D["mm"]:
    groups.setdefault((e["cat"], e["mesh"]), []).extend(e["xf"])
for (cat, mesh), xfs in groups.items():
    p = mm_folder.get(mesh)
    if not p:
        L("BRSTRUCT WARN mm mesh missing %s" % mesh); continue
    sm = load(p)
    a = eas.spawn_actor_from_class(unreal.Actor, unreal.Vector(0, 0, 0))
    a.set_actor_label("ISM_%s_%s" % (cat, mesh)); a.set_folder_path("Structures/" + cat + "_Instanced")
    comp = add_component(a, unreal.HierarchicalInstancedStaticMeshComponent)
    comp.set_static_mesh(sm)
    for k, s in enumerate(sm.static_materials):
        comp.set_material(k, role_mi(str(s.material_slot_name)))
    comp.add_instances([ue_transform(x) for x in xfs], False, True)
    cnt("mm_instances", len(xfs))

# --- labels (distance boards / number boards): TextRender, faces +X, reads along -Y
for l in D["labels"]:
    a = eas.spawn_actor_from_class(unreal.TextRenderActor, unreal.Vector(*l["loc"]))
    q = unreal.Quat(*l["quat"])
    a.set_actor_rotation(q.rotator(), False)
    a.set_actor_label("Label_%s_%s" % (l["cat"], l["text"])); a.set_folder_path("Structures/Labels")
    tr = a.text_render
    try:
        tr.set_text(l["text"])
    except Exception:
        tr.set_editor_property("text", l["text"])
    tr.set_editor_property("world_size", l["world_size"])
    tr.set_editor_property("horizontal_alignment", unreal.HorizTextAligment.EHTA_CENTER)
    tr.set_editor_property("vertical_alignment", unreal.VerticalTextAligment.EVRTA_TEXT_CENTER)
    c = l["color"]
    tr.set_editor_property("text_render_color", unreal.Color(int(c[2] * 255), int(c[1] * 255), int(c[0] * 255), 255))
    cnt("labels")

# --- decals (contact dust / soil splash)
_dec = {}
for d in D["decals"]:
    tex = tex_for_res(d["tex"])
    if not tex:
        cnt("decal_missing_tex"); continue
    m = d["modulate"]
    key = "MI_BR_Decal_%s_%02d_%02d" % (os.path.basename(d["tex"]).split(".")[0], int(m[0] * 10), int(round(m[3] * 20)))
    if key not in _dec:
        _dec[key] = make_mi(key, MAT + "/M_BR_Decal", {"Strength": round(m[3] * 20) / 20.0},
                            {"Tint": [srgb2lin(m[0]), srgb2lin(m[1]), srgb2lin(m[2]), 1]}, {"DecalTex": tex})
    xf = ue_transform(d["xf"])
    rot = unreal.MathLibrary.compose_rotators(unreal.Rotator(0, -90, 0), xf.rotation.rotator())   # local X -> down
    a = eas.spawn_actor_from_class(unreal.DecalActor, xf.translation, rot)
    a.set_actor_label("Decal_%s" % d["cat"]); a.set_folder_path("Structures/Decals")
    dc = a.decal
    dc.set_decal_material(_dec[key])
    s = d["size"]; sc = xf.scale3d
    dc.set_editor_property("decal_size", unreal.Vector(s[1] * 50.0 * sc.z, s[0] * 50.0 * sc.y, s[2] * 50.0 * sc.x))
    dc.set_editor_property("fade_screen_size", 0.004)
    cnt("decals")

# --- verification: every target centre lies inside a procedural target mesh (plate) bounds
pt = proc_actors.get("proc_Targets", [])
for t in D["targets"]:
    c = unreal.Vector(*t["center_ue"])
    hits = []
    for a in pt:
        o, e = a.get_actor_bounds(False)
        if abs(c.x - o.x) <= e.x + 3 and abs(c.y - o.y) <= e.y + 3 and abs(c.z - o.z) <= e.z + 3:
            hits.append(a.get_actor_label())
    L("BRSTRUCT verify target %-10s centre UE=(%.0f, %.0f, %.0f) inside %d proc meshes %s" % (t["id"], c.x, c.y, c.z, len(hits), hits[:3]))
# shed slab: Godot x -15..15, z -1.5..7.5 -> UE X -750..150, Y -1500..1500
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.StaticMeshActor):
    if a.get_actor_label().endswith("_shed_slab"):
        o, e = a.get_actor_bounds(False)
        L("BRSTRUCT verify shed_slab X %.1f..%.1f Y %.1f..%.1f Z %.1f..%.1f (expect X -750..150, Y -1500..1500, Z -20..0)" % (
            o.x - e.x, o.x + e.x, o.y - e.y, o.y + e.y, o.z - e.z, o.z + e.z))

# collision: complex-as-simple for the concave meshes, no collision on wires / decal meshes (collision_policy.py)
import collision_policy
importlib.reload(collision_policy)
collision_policy.apply(world, save_meshes=not os.environ.get("BR_NO_SAVE"))

L("BRSTRUCT stats %s" % stats)
if not os.environ.get("BR_NO_SAVE"):
    ok = unreal.EditorLoadingAndSavingUtils.save_map(world, MAP)
    L("BRSTRUCT saved %s ok=%s" % (MAP, ok))
L("BRSTRUCT DONE")
