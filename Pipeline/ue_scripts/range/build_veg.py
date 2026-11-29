# Builds the vegetation species meshes (lod0 + lod1/lod2 as classic LODs, Nanite per BR_VEG_NANITE) + MIs, and
# /Game/Maps/Range_Veg.umap with one HISM actor per species from ue/veg.json (prep_veg.py).
#   ue-py build_veg.py            env: BR_VEG_NANITE=0|1 (default 1), BR_VEG_ONLY=fir_a,..., BR_VEG_MAX=<n per species>
import array, json, os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/range")
import importlib, brlib
importlib.reload(brlib)
from brlib import *

HERE = "C:/Users/confido_employee/ue_scripts/range"
MAP = "/Game/Maps/Range_Veg"
VEG = "/Game/Range/Content/Veg"
SRC = "/Game/Imported/Range/Models/veg"
NANITE = os.environ.get("BR_VEG_NANITE", "1") == "1"
ONLY = [s for s in os.environ.get("BR_VEG_ONLY", "").split(",") if s]
MAXN = int(os.environ.get("BR_VEG_MAX", "0"))
J = json.load(open(HERE + "/ue/veg.json"))
MATS = json.load(open(HERE + "/dump/materials.json"))
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
ESML = unreal.EditorStaticMeshLibrary
# per kind: (end cull cm, cast shadow, LOD screen sizes lod1, lod2)
KIND = {"conifer": (0.0, True), "broadleaf": (0.0, True), "shrub": (0.0, True), "flower": (0.0, False), "grass": (0.0, False), "ground": (0.0, False)}


def foliage_mi(src, sp):
    tex, sc, vec, parent = gltf_params(src)
    base = vec.get("BaseColorFactor")
    bc = [base.r, base.g, base.b, 1.0] if base else [1, 1, 1, 1]
    return make_mi(safe("MI_BR_Veg_%s_%s" % (sp, src.get_name())), M_FOL, {"Roughness": 0.65},
                   {"BaseTint": bc}, {"BaseColorTex": tex.get("BaseColorTexture"), "NormalTex": tex.get("NormalTexture")})


def set_nanite(sm, on):
    ns = sm.get_editor_property("nanite_settings")
    ns.set_editor_property("enabled", on)
    for f, v in (("preserve_area", True),):
        try:
            ns.set_editor_property(f, v)
        except Exception:
            pass
    sm.set_editor_property("nanite_settings", ns)


# Nanite renders these alpha-card trees wrongly up close (detached / floating leaf cards, verified offscreen for
# NONE / PRESERVE_AREA / VOXELIZE shape preservation), and set_lod_from_static_mesh fails in the commandlet, so each
# species gets one mesh per LOD and one HISM per LOD with camera-distance cull bands (classic meshes near, Nanite lod2
# for the far band where the card defect is sub-pixel).  BANDS[kind] = [(lod, start_m, end_m, nanite), ...]
BANDS = {"conifer": [(0, 0, 70, False), (1, 70, 250, False), (2, 250, 0, NANITE)],
         "broadleaf": [(0, 0, 70, False), (1, 70, 250, False), (2, 250, 0, NANITE)],
         "shrub": [(0, 0, 40, False), (1, 40, 150, False), (2, 150, 1500, NANITE)],
         "flower": [(0, 0, 120, False)], "grass": [(0, 0, 65, False)]}


def species_mesh(sp, kind, lod, nanite):
    dst = "%s/SM_BR_%s_LOD%d" % (VEG, sp, lod)
    src = list_meshes("%s/%s" % (SRC, sp)) if kind == "flower" else list_meshes("%s/%s_lod%d" % (SRC, sp, lod))
    if eal.does_asset_exist(dst):
        eal.delete_asset(dst)
    sm = eal.duplicate_asset(list(src.values())[0], dst)
    for i, s in enumerate(sm.static_materials):
        m = s.material_interface
        if m is None:
            continue
        tex, sc, vec, parent = gltf_params(m) if isinstance(m, unreal.MaterialInstance) else ({}, {}, {}, "")
        if "Mask" in parent or kind == "flower":
            mi = foliage_mi(m, sp)
        else:
            mi = mi_from_gltf(m, 1.0, "_" + sp)
        sm.set_material(i, mi)
    set_nanite(sm, nanite)
    eal.save_loaded_asset(sm)
    L("BRVEG mesh %s nanite=%s slots=%d" % (dst, nanite, len(sm.static_materials)))
    return sm


def ground_mi(role):
    info = MATS.get(role, {})
    sh = os.path.basename(info.get("shader", ""))
    prm = info.get("params", {})
    if sh == "grass.gdshader":
        b = prm.get("base_color", [0.3, 0.34, 0.21, 1]); t = prm.get("tip_color", [0.44, 0.48, 0.3, 1])
        return make_mi(safe("MI_BR_Grass_%s" % role), MAT + "/M_BR_Grass", {},
                       {"BaseColor": [srgb2lin(b[0]), srgb2lin(b[1]), srgb2lin(b[2]), 1], "TipColor": [srgb2lin(t[0]), srgb2lin(t[1]), srgb2lin(t[2]), 1]})
    if sh in ("ground_cover.gdshader", "ground_plant.gdshader"):
        return make_mi(safe("MI_BR_Cover_%s" % role), M_FOL, {"Roughness": 0.7}, {"BaseTint": [float(prm.get("albedo_mul", 1.0))] * 3 + [1]},
                       {"BaseColorTex": tex_for_res(prm.get("albedo_tex")), "NormalTex": tex_for_res(prm.get("nrm_tex") or prm.get("normal_tex"))})
    if sh == "ground_scatter.gdshader":
        alb, nrm, orm = tex_for_res(prm.get("albedo_tex")), tex_for_res(prm.get("normal_tex")), tex_for_res(prm.get("orm_tex"))
        return make_mi(safe("MI_BR_Scatter_%s" % role), M_PBR, {"UseBaseTex": 1 if alb else 0, "UseARM": 1 if orm else 0, "Roughness": 1, "Metallic": 0,
                       "NormalStrength": 1 if nrm else 0}, {"BaseTint": [1, 1, 1, 1]}, {"BaseColorTex": alb, "ARMTex": orm, "NormalTex": nrm})
    if info.get("class") in ("StandardMaterial3D", "ORMMaterial3D"):
        a = info.get("albedo", [1, 1, 1, 1])
        alb, arm, nrm = tex_for_res(info.get("albedo_tex")), tex_for_res(info.get("rough_tex") or info.get("ao_tex")), tex_for_res(info.get("normal_tex"))
        blend = unreal.BlendMode.BLEND_MASKED if info.get("transparency", 0) in (1, 2, 3) else None
        return make_mi(safe("MI_BR_role_%s" % role), M_PBR, {"UseBaseTex": 1 if alb else 0, "UseARM": 1 if arm else 0, "Roughness": info.get("rough", 1.0),
                       "Metallic": info.get("metal", 0.0), "NormalStrength": 1 if nrm else 0, "UseAlpha": 1 if blend else 0},
                       {"BaseTint": [srgb2lin(a[0]), srgb2lin(a[1]), srgb2lin(a[2]), 1]}, {"BaseColorTex": alb, "ARMTex": arm, "NormalTex": nrm}, blend, blend is not None)
    L("BRVEG WARN unmapped ground role %s (%s)" % (role, sh))
    return None


def ground_mesh(mesh_name):
    p = list_meshes("/Game/Range/Content/Dump/mm_meshes").get(mesh_name)
    if not p:
        return None
    sm = load(p)
    for i, s in enumerate(sm.static_materials):
        mi = ground_mi(str(s.material_slot_name))
        if mi:
            sm.set_material(i, mi)
    set_nanite(sm, False)
    eal.save_loaded_asset(sm)
    return sm


def grass_mesh(mesh_name):
    p = list_meshes("/Game/Range/Content/Dump/mm_meshes").get(mesh_name)
    sm = load(p)
    for i, s in enumerate(sm.static_materials):
        role = str(s.material_slot_name)
        prm = MATS.get(role, {}).get("params", {})
        b = prm.get("base_color", [0.3, 0.34, 0.21, 1]); t = prm.get("tip_color", [0.44, 0.48, 0.3, 1])
        mi = make_mi(safe("MI_BR_Grass_%s" % role), MAT + "/M_BR_Grass", {},
                     {"BaseColor": [srgb2lin(b[0]), srgb2lin(b[1]), srgb2lin(b[2]), 1], "TipColor": [srgb2lin(t[0]), srgb2lin(t[1]), srgb2lin(t[2]), 1]})
        sm.set_material(i, mi)
    set_nanite(sm, False)
    eal.save_loaded_asset(sm)
    return sm


def read_xf(fn):
    a = array.array("f")
    with open(HERE + "/ue/" + fn, "rb") as f:
        a.frombytes(f.read())
    n = len(a) // 10
    if MAXN:
        n = min(n, MAXN)
    return [unreal.Transform(unreal.Vector(a[i * 10], a[i * 10 + 1], a[i * 10 + 2]),
                             unreal.Quat(a[i * 10 + 3], a[i * 10 + 4], a[i * 10 + 5], a[i * 10 + 6]).rotator(),
                             unreal.Vector(a[i * 10 + 7], a[i * 10 + 8], a[i * 10 + 9])) for i in range(n)]


for s_ in J["species"]:       # single-mesh species assets of the first (all-Nanite) pass
    if eal.does_asset_exist("%s/SM_BR_%s" % (VEG, s_["id"])):
        eal.delete_asset("%s/SM_BR_%s" % (VEG, s_["id"]))
if eal.does_directory_exist("/Game/Range/Content/Test"):
    eal.delete_directory("/Game/Range/Content/Test")
if eal.does_asset_exist(MAP):
    eal.delete_asset(MAP)
world = unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
total = 0
for s in J["species"]:
    sp, kind = s["id"], s["kind"]
    if ONLY and sp not in ONLY:
        continue
    xs = read_xf(s["file"])
    a = eas.spawn_actor_from_class(unreal.Actor, unreal.Vector(0, 0, 0))
    a.set_actor_label("Veg_%s" % sp); a.set_folder_path("Vegetation/" + kind)
    shadow = KIND[kind][1]
    bands = BANDS[kind] if kind != "ground" else [(0, 0, (s.get("vis") or 60.0), False)]
    if kind == "ground":
        shadow = bool(s.get("shadow"))
    for lod, c0, c1, nan in bands:
        sm = grass_mesh(sp) if kind == "grass" else (ground_mesh(sp) if kind == "ground" else species_mesh(sp, kind, lod, nan))
        if sm is None:
            L("BRVEG WARN missing mesh %s" % sp); continue
        comp = add_component(a, unreal.HierarchicalInstancedStaticMeshComponent)
        comp.set_static_mesh(sm)
        comp.set_editor_property("instance_start_cull_distance", int(c0 * 100))
        comp.set_editor_property("instance_end_cull_distance", int(c1 * 100))
        comp.set_editor_property("cast_shadow", shadow)
        comp.set_editor_property("mobility", unreal.ComponentMobility.STATIC)
        if kind in ("grass", "flower", "ground") or lod > 0:
            comp.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
        B = 20000
        for i in range(0, len(xs), B):
            comp.add_instances(xs[i:i + B], False, True)
        L("BRVEG placed %s %s lod%d n=%d band %s-%s m nanite=%s" % (kind, sp, lod, len(xs), c0, c1, nan))
    total += len(xs)
L("BRVEG total instances %d" % total)
ok = unreal.EditorLoadingAndSavingUtils.save_map(world, MAP)
L("BRVEG saved %s ok=%s" % (MAP, ok))
L("BRVEG DONE")
