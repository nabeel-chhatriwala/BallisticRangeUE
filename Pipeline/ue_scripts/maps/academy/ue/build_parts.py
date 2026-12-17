# W14 ACADEMY step 3 (ue-py): materials (/Game/BRMaps/Academy/Materials) + parametric part meshes (/Game/BRMaps/Academy/Meshes).
#   textures: CC0 sets from C:/Users/confido_employee/ue_assets_w14/academy/tex (LICENSES.md) + generated ones (data/tex) + the
#   game's W3 shed sets (referenced, not modified). Parts: data/glb/*.glb from blender/parts.py; slot names = roles -> ROLE_MI.
#   Args (optional) data/parts_args.json {"only": [names], "skip_tex": true}
import glob, json, os, sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/academy/ue")
import acalib as K
import unreal
from acalib import L

MAT = K.ASSETS + "/Materials"
TEXD = K.ASSETS + "/Textures"
MESH = K.ASSETS + "/Meshes"
SRC = "C:/Users/confido_employee/ue_assets_w14/academy/tex"
try:
    ARGS = json.load(open(K.DATA + "/parts_args.json"))
except Exception:
    ARGS = {}

# ------------------------------------------------------------------------------------------------ textures
def ph_set(pid, short):
    """Poly Haven set -> T_ACA_<short>_D / _N / _ARM"""
    out = {}
    for kind, suf, kw in (("D", "Diffuse", {}), ("N", "nor_dx", {"normal": True}), ("ARM", "arm", {"masks": True})):
        path = TEXD + "/T_ACA_%s_%s" % (short, kind)
        if ARGS.get("skip_tex") and K.load(path):
            out[kind] = K.load(path); continue
        f = glob.glob("%s/%s/%s_%s_2k.*" % (SRC, pid, pid, suf))
        assert f, (pid, suf)
        out[kind] = K.import_tex(f[0].replace("\\", "/"), TEXD, "T_ACA_%s_%s" % (short, kind), **kw)
    return out


TX = {}
for pid, short in (("brown_planks_05", "Planks"), ("stacked_stone_wall", "Stone"), ("rusty_metal_02", "Rust"),
                   ("box_profile_metal_sheet", "BoxProfile"), ("plywood", "Plywood")):
    TX[short] = ph_set(pid, short)
GEN = {}
for n in ("T_ACA_Numbers", "T_ACA_Honours", "T_ACA_Flag_a", "T_ACA_Flag_b", "T_ACA_Flag_c", "T_ACA_Skid"):
    p = TEXD + "/" + n
    GEN[n] = K.load(p) if (ARGS.get("skip_tex") and K.load(p)) else K.import_tex(K.DATA + "/tex/%s.png" % n, TEXD, n)
W3 = "/Game/Range/Hero/ShedTex/T_W3_shed_"

# ------------------------------------------------------------------------------------------------ material instances
def pbr(name, d=None, n=None, arm=None, tint=(1, 1, 1), rough=0.7, metal=0.0, uv=1.0, nstr=1.0, two=None):
    mi = K.make_mi(name, K.M_PBR, MAT,
                   scalars={"UseBaseTex": 1.0 if d else 0.0, "UseARM": 1.0 if arm else 0.0, "Roughness": rough, "Metallic": metal,
                            "NormalStrength": nstr if n else 0.0, "UVScale": uv, "AOStrength": 1.0},
                   vectors={"BaseTint": tint}, textures={k: v for k, v in (("BaseColorTex", d), ("NormalTex", n), ("ARMTex", arm)) if v})
    if two is not None:
        bpo = mi.get_editor_property("base_property_overrides")
        bpo.set_editor_property("override_two_sided", True)
        bpo.set_editor_property("two_sided", two)
        mi.set_editor_property("base_property_overrides", bpo)
        K.MEL.update_material_instance(mi)
        K.save_asset(mi)
    return mi


def w3(kind):
    return (W3 + kind + "_albedo", W3 + kind + "_normal", W3 + kind + "_orm")


ROLE_MI = {}
c = w3("concrete"); ROLE_MI["concrete"] = pbr("MI_ACA_Concrete", c[0], c[1], c[2], tint=(0.95, 0.95, 0.93), uv=0.45)
g = w3("galv"); ROLE_MI["galv"] = pbr("MI_ACA_Galv_Corrugated", g[0], g[1], g[2], uv=0.5, metal=1.0)
s = w3("steel_paint")
ROLE_MI["steel"] = pbr("MI_ACA_Steel_Painted", s[0], s[1], s[2], tint=(0.32, 0.38, 0.36), uv=0.6)
ROLE_MI["steel_y"] = pbr("MI_ACA_Steel_Yellow", s[0], s[1], s[2], tint=(1.6, 1.15, 0.12), uv=0.6)
ROLE_MI["white"] = pbr("MI_ACA_Steel_PaintWhite", s[0], s[1], s[2], tint=(1.9, 1.9, 1.85), uv=0.6)
ROLE_MI["redpaint"] = pbr("MI_ACA_Steel_PaintRed", s[0], s[1], s[2], tint=(1.3, 0.12, 0.08), uv=0.6)
t = TX["Planks"]; ROLE_MI["timber"] = pbr("MI_ACA_Timber_Planks", t["D"], t["N"], t["ARM"], uv=0.5)
t = TX["Plywood"]; ROLE_MI["plywood"] = pbr("MI_ACA_Plywood", t["D"], t["N"], t["ARM"], uv=0.45, tint=(0.9, 0.85, 0.8))
t = TX["BoxProfile"]; ROLE_MI["cladding"] = pbr("MI_ACA_Metal_Cladding", t["D"], t["N"], t["ARM"], uv=0.4, tint=(0.55, 0.75, 0.62))
t = TX["Rust"]; ROLE_MI["rust"] = pbr("MI_ACA_Metal_Rust", t["D"], t["N"], t["ARM"], uv=0.5)
ROLE_MI["burnt"] = pbr("MI_ACA_Metal_Burnt", t["D"], t["N"], t["ARM"], uv=0.5, tint=(0.18, 0.15, 0.13))
t = TX["Stone"]; ROLE_MI["stone"] = pbr("MI_ACA_Stone_Drywall", t["D"], t["N"], t["ARM"], uv=0.55)
ROLE_MI["glass"] = pbr("MI_ACA_Glass", tint=(0.03, 0.035, 0.04), rough=0.06, metal=0.3)
ROLE_MI["rubber"] = pbr("MI_ACA_Rubber", tint=(0.03, 0.03, 0.03), rough=0.85)
ROLE_MI["orange"] = pbr("MI_ACA_Plastic_Orange", tint=(0.95, 0.22, 0.02), rough=0.45)
ROLE_MI["numbers"] = pbr("MI_ACA_Plywood_SignNumbers", GEN["T_ACA_Numbers"], rough=0.6)
ROLE_MI["honours"] = pbr("MI_ACA_Hardwood_Honours", GEN["T_ACA_Honours"], rough=0.35)
for k in "abc":   # the game's flutter cloth material (WPO from MPC_BR_Wind; UV.x 0 at the hoist)
    ROLE_MI["flag_" + k] = K.make_mi("MI_ACA_Flag_" + k, "/Game/Range/Hero/Materials/M_W3_Flag", MAT, textures={"BaseColorTex": GEN["T_ACA_Flag_" + k]})
ROLE_MI["berm"] = K.load(K.ASSETS + "/Terrain/MI_ACA_Berm")
glow = K.load(K.ASSETS + "/Lighting/M_ACA_Glow")
ROLE_MI["red_glow"] = K.make_mi("MI_ACA_Light_Red", glow, MAT, scalars={"Intensity": 25.0}, vectors={"Color": (1.0, 0.04, 0.02)}) if glow else ROLE_MI["redpaint"]
# decal: skid marks (M_BR_Decal child)
dec = K.load("/Game/Range/Materials/M_BR_Decal")
if dec:
    names = [str(x) for x in K.MEL.get_texture_parameter_names(dec)]
    L("ACA decal params tex=%s scalars=%s" % (names, [str(x) for x in K.MEL.get_scalar_parameter_names(dec)]))
    K.make_mi("MI_ACA_Decal_Skid", dec, MAT, textures={names[0]: GEN["T_ACA_Skid"]} if names else None)
L("ACA materials %d" % len(ROLE_MI))

# ------------------------------------------------------------------------------------------------ meshes
SUB = unreal.StaticMeshEditorSubsystem()
files = sorted(glob.glob(K.DATA + "/glb/*.glb"))
only = ARGS.get("only")
n_ok = 0
for f in files:
    name = os.path.splitext(os.path.basename(f))[0]
    if only and name not in only:
        continue
    dest = MESH + "/" + name
    if K.eal.does_directory_exist(dest):
        K.eal.delete_directory(dest)
    K.import_file(f.replace("\\", "/"), dest, name, save=False)
    sm = None
    for a in K.eal.list_assets(dest, recursive=True, include_folder=False):
        o = K.eal.load_asset(a.split(".")[0])
        if isinstance(o, unreal.StaticMesh):
            sm = o
    if sm is None:
        unreal.log_warning("ACA PART %s: no static mesh imported" % name)
        continue
    mats = list(sm.get_editor_property("static_materials"))
    for i, m in enumerate(mats):      # (struct copies: assign through StaticMesh.set_material, not the copy)
        slot = str(m.get_editor_property("material_slot_name"))
        role = slot.split(".")[0]
        mi = ROLE_MI.get(role)
        if mi is None:
            unreal.log_warning("ACA PART %s: unknown slot %s" % (name, slot))
            continue
        sm.set_material(i, mi)
    mats = list(sm.get_editor_property("static_materials"))
    bs = SUB.get_lod_build_settings(sm, 0)
    for k, v in (("recompute_normals", False), ("recompute_tangents", True), ("use_mikk_t_space", True), ("generate_lightmap_u_vs", False)):
        bs.set_editor_property(k, v)
    SUB.set_lod_build_settings(sm, 0, bs)
    ns = sm.get_editor_property("nanite_settings")
    ns.enabled = not name.startswith(("SM_ACA_Flag_", "SM_ACA_Backdrop", "SM_ACA_AxisTest"))
    SUB.set_nanite_settings(sm, ns, True)
    body = sm.get_editor_property("body_setup")
    if body:
        body.set_editor_property("collision_trace_flag", unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
    K.save_asset(sm)
    # drop the importer's own materials / textures (the mesh now uses ours)
    for a in K.eal.list_assets(dest, recursive=True, include_folder=False):
        p = a.split(".")[0]
        if p != sm.get_path_name().split(".")[0]:
            K.eal.delete_asset(p)
    # the delete nulls the mesh's remaining hard references to those importer assets in memory: persist that (else the game logs
    # "LoadErrors ... dependent package .../Materials/<role> was not available" for every part)
    sm.modify()
    K.save_asset(sm)
    b = sm.get_bounding_box()
    L("ACA PART %s -> %s bounds min(%.2f %.2f %.2f) max(%.2f %.2f %.2f) slots %s" % (
        name, sm.get_path_name().split(".")[0], b.min.x / 100, b.min.y / 100, b.min.z / 100, b.max.x / 100, b.max.y / 100, b.max.z / 100,
        [(str(m.get_editor_property("material_slot_name")), m.get_editor_property("material_interface").get_name() if m.get_editor_property("material_interface") else None) for m in mats]))
    n_ok += 1
L("ACA_PARTS_DONE %d" % n_ok)
