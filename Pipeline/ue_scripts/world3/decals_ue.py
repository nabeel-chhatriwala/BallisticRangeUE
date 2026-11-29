# WORLD3 decals: M_W3_Decal (DBuffer: colour, normal, roughness; atlas cell select) + MIs + DecalActors in Range_Structures
# (folder Structures/W3_Decals, labels W3Decal_*; re-running deletes and re-places them).  run.sh gpu decals_ue.py
import json, math, os, random, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/world3")
import importlib, w3lib
importlib.reload(w3lib)
from w3lib import *

SRC = "C:/Users/confido_employee/ue_assets_world/decals"
DDIR = HERO + "/Decals"
M_DEC = HMAT + "/M_W3_Decal"
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
DEF_N = unreal.load_object(None, "/Engine/EngineMaterials/DefaultNormal.DefaultNormal")


def build_material():
    m = new_mat(M_DEC)
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    tc = E(m, unreal.MaterialExpressionTextureCoordinate, -1600, 0)
    cell = vec(m, "Cell", (0, 0, 0, 0), -1600, 150)                 # R, G = cell index
    grid = vec(m, "Grid", (1, 1, 0, 0), -1600, 260)                 # R, G = cols, rows
    cxy = E(m, unreal.MaterialExpressionComponentMask, -1400, 120)
    cxy.set_editor_property("r", True); cxy.set_editor_property("g", True); cxy.set_editor_property("b", False); cxy.set_editor_property("a", False)
    MEL.connect_material_expressions(cell, "", cxy, "")
    czw = E(m, unreal.MaterialExpressionComponentMask, -1400, 220)
    czw.set_editor_property("r", True); czw.set_editor_property("g", True); czw.set_editor_property("b", False); czw.set_editor_property("a", False)
    MEL.connect_material_expressions(grid, "", czw, "")
    add = E(m, unreal.MaterialExpressionAdd, -1250, 50)
    MEL.connect_material_expressions(tc, "", add, "A"); MEL.connect_material_expressions(cxy, "", add, "B")
    div = E(m, unreal.MaterialExpressionDivide, -1100, 80)
    MEL.connect_material_expressions(add, "", div, "A"); MEL.connect_material_expressions(czw, "", div, "B")
    t = E(m, unreal.MaterialExpressionTextureSampleParameter2D, -900, -100)
    t.set_editor_property("parameter_name", "DecalTex")
    t.set_editor_property("texture", unreal.load_asset(DDIR + "/T_W3_Oil"))
    MEL.connect_material_expressions(div, "", t, "UVs")
    tint = vec(m, "Tint", (1, 1, 1, 1), -900, 120)
    base = E(m, unreal.MaterialExpressionMultiply, -600, -100)
    MEL.connect_material_expressions(t, "RGB", base, "A"); MEL.connect_material_expressions(tint, "", base, "B")
    MEL.connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
    op = E(m, unreal.MaterialExpressionMultiply, -600, 50)
    MEL.connect_material_expressions(t, "A", op, "A"); MEL.connect_material_expressions(scalar(m, "Strength", 1.0, -900, 250), "", op, "B")
    MEL.connect_material_property(op, "", unreal.MaterialProperty.MP_OPACITY)
    MEL.connect_material_property(scalar(m, "Roughness", 0.7, -600, 200), "", unreal.MaterialProperty.MP_ROUGHNESS)
    n = E(m, unreal.MaterialExpressionTextureSampleParameter2D, -900, 400)
    n.set_editor_property("parameter_name", "NormalTex"); n.set_editor_property("texture", DEF_N)
    n.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    MEL.connect_material_expressions(div, "", n, "UVs")
    flat = E(m, unreal.MaterialExpressionConstant3Vector, -900, 600)
    flat.set_editor_property("constant", unreal.LinearColor(0, 0, 1, 0))
    lp = E(m, unreal.MaterialExpressionLinearInterpolate, -600, 450)
    MEL.connect_material_expressions(flat, "", lp, "A"); MEL.connect_material_expressions(n, "RGB", lp, "B")
    MEL.connect_material_expressions(scalar(m, "NormalStrength", 0.0, -900, 700), "", lp, "Alpha")
    MEL.connect_material_property(lp, "", unreal.MaterialProperty.MP_NORMAL)
    MEL.recompile_material(m)
    eal.save_loaded_asset(m)


def import_textures():
    out = {}
    for f in sorted(os.listdir(SRC)):
        if not f.endswith(".png"):
            continue
        n = f[:-4]
        imp(SRC + "/" + f, DDIR, name=n, save=False)
        t = eal.load_asset(DDIR + "/" + n)
        if n.endswith("_n"):
            t.set_editor_property("srgb", False)
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
            t.set_editor_property("flip_green_channel", True)
        else:
            t.set_editor_property("srgb", True)
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        t.set_editor_property("compression_no_alpha", False)
        L("W3DEC tex %s %dx%d noalpha=%s srgb=%s" % (n, t.blueprint_get_size_x(), t.blueprint_get_size_y(), t.get_editor_property("compression_no_alpha"), t.get_editor_property("srgb")))
        t.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
        t.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
        eal.save_loaded_asset(t)
        out[n] = t
    return out


def mi(name, tex, cell, rough, strength=1.0, tint=(1, 1, 1, 1), ntex=None, nstr=0.0):
    t = {"DecalTex": tex}
    if ntex:
        t["NormalTex"] = ntex
    return make_mi(name, M_DEC, {"Roughness": rough, "Strength": strength, "NormalStrength": nstr},
                   {"Cell": [float(cell[0]), float(cell[1]), 0, 0], "Grid": [float(cell[2]), float(cell[3]), 0, 0], "Tint": list(tint)}, t, folder=DDIR)


def g2u(x, y, z):
    return unreal.Vector(-z * 100.0, x * 100.0, y * 100.0)


T = import_textures()
build_material()
random.seed(3)
placements = []          # (label, material, location(UE), rotator, size(UE half extents: depth, width, height))
# lane numbers 1..7 on the slab walkway behind each shooting position (readable from behind the bench)
for i in range(7):
    x = -9.0 + 3.0 * i
    m_ = mi("MI_W3_Lane_%d" % (i + 1), T["T_W3_LaneNums"], (i, 0, 8, 1), 0.62, 0.9)
    placements.append(("W3Decal_Lane%d" % (i + 1), m_, g2u(x, 0.0, 1.85), unreal.Rotator(0, -90, 270), (6.0, 24.0, 24.0)))
# oil / fuel stains: yard gravel by the generator / barrels, rear walkway of the shed
oils = [((21.0, 9.0), 0.9), ((22.6, 10.6), 0.7), ((20.2, 11.4), 1.2), ((24.6, 9.2), 0.6), ((-1.6, 5.6), 0.55), ((2.3, 6.4), 0.45),
        ((-17.0, 16.2), 1.0), ((-19.4, 18.0), 0.8)]
for k, ((x, z), s) in enumerate(oils):
    m_ = mi("MI_W3_Oil_%d" % (k % 4), T["T_W3_Oil"], (k % 2, (k // 2) % 2, 2, 2), 0.32, 0.85)
    placements.append(("W3Decal_Oil%d" % k, m_, g2u(x, 0.0, z), unreal.Rotator(0, -90, random.uniform(0, 360)), (6.0, s * 50.0, s * 50.0)))
# bullet holes in the 25 m timber backstop (rounds through the paper target): tight group + flyers
yaw_bs = math.radians(8.0)
nrm = (math.sin(yaw_bs), math.cos(yaw_bs))                        # godot face normal (x, z)
for k in range(18):
    if k < 11:
        dx, dy = random.gauss(0, 0.06), random.gauss(0, 0.06)
    else:
        dx, dy = random.uniform(-0.55, 0.55), random.uniform(-0.45, 0.4)
    gx = -4.12 + dx * math.cos(yaw_bs); gz = -28.25 - dx * math.sin(yaw_bs)
    m_ = mi("MI_W3_Hole_%d" % (k % 16), T["T_W3_Holes"], (k % 4, (k // 4) % 4, 4, 4), 0.85, 1.0, ntex=T["T_W3_Holes_n"], nstr=1.0)
    s = random.uniform(3.2, 4.5)
    placements.append(("W3Decal_Hole%d" % k, m_, g2u(gx, 1.42 + dy, gz), unreal.Rotator(random.uniform(0, 360), 0, -8.0), (25.0, s, s)))
# rust run-off on the yard container's long wall facing the range (z = 13.6 - 1.275)
for k, x in enumerate([]):            # rust run-off on the container: did not show in stills (open issue) -> disabled
    m_ = mi("MI_W3_Rust_%d" % k, T["T_W3_RustRun"], (k, 0, 4, 1), 0.85, 0.8)
    placements.append(("W3Decal_Rust%d" % k, m_, g2u(x, 1.7, 12.32), unreal.Rotator(0, 0, 180.0), (90.0, 28.0, 85.0)))

unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Structures")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.DecalActor):
    if a.get_actor_label().startswith("W3Decal_"):
        eas.destroy_actor(a)
swaps = load_swaps()
for label, m_, loc, rot, size in placements:
    a = eas.spawn_actor_from_class(unreal.DecalActor, loc, rot)
    a.set_actor_label(label); a.set_folder_path("Structures/W3_Decals")
    d = a.decal
    d.set_decal_material(m_)
    d.set_editor_property("decal_size", unreal.Vector(*size))
    d.set_editor_property("fade_screen_size", 0.002)
    record(swaps, label, 0, "added", None, pathname(m_))
L("W3DEC placed %d decals" % len(placements))
# target stands: no dust-decal streaks on the new boards / frames
n = 0
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.StaticMeshActor):
    c = a.static_mesh_component
    if c.static_mesh and c.static_mesh.get_name().startswith("W3_Stand_"):
        c.set_editor_property("receives_decals", False)
        record(swaps, a.get_actor_label(), 0, "receives_decals", True, False)
        n += 1
L("W3DEC stands receives_decals off: %d" % n)
save_swaps(swaps)
ok = unreal.EditorLoadingAndSavingUtils.save_map(world, "/Game/Maps/Range_Structures")
L("W3DEC saved %s" % ok)
