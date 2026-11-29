# VEG2 step 3: real grass.
#  * imports the procedural clumps (gen_grass.py glTFs) -> /Game/Range/Content/Veg2/Grass/SM_V2_*
#  * M_BR_Grass v2 (rebuilt in place): terrain-matched blade colour (grass_tone port), blade AO, wind bend + distance shrink
#  * LandscapeGrassTypes LGT_V2_{Lawn,Meadow,Weeds,Forest}
#  * M_RangeLandscape / M_RangeLandscape_Hole: + "BR grass weights" Custom + LandscapeGrassOutput (splat-driven weights)
#   run.sh gpu build_grass.py      (env VEG2_GRASS_STEPS=import,mat,lgt,land  default all)
import os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/veg2")
import importlib, v2lib, grass_hlsl
importlib.reload(v2lib); importlib.reload(grass_hlsl)
from v2lib import *
from grass_hlsl import GRASS_COL, GRASS_WPO, GRASS_WEIGHTS

# steps from veg2/grass_steps.txt (WSL env vars do not reach the Windows UE process); default all
_sf = HERE + "/grass_steps.txt"
STEPS = (open(_sf).read().strip() if os.path.exists(_sf) else "import,mat,lgt,land").split(",")
L("VEG2G steps %s" % STEPS)
GD = V2 + "/Grass"
ESML = unreal.EditorStaticMeshLibrary
MESHES = ["grass_lawn_a", "grass_lawn_b", "grass_meadow_a", "grass_meadow_b", "grass_tuft_weed"]


def find_mesh(name):
    for a in eal.list_assets(GD, recursive=True, include_folder=False):
        p = a.split(".")[0]
        if p.split("/")[-1] == name and isinstance(load(p), unreal.StaticMesh):
            return load(p)
    return None


# ------------------------------------------------------------------ material
def build_grass_mat():
    path = MAT + "/M_BR_Grass"
    m = load(path)
    if m is None:
        m = AT.create_asset("M_BR_Grass", MAT, unreal.Material, unreal.MaterialFactoryNew())
    MEL.delete_all_material_expressions(m)
    usage(m, nanite=False)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
    vc = E(m, unreal.MaterialExpressionVertexColor, -1300, 0)
    pv = E(m, unreal.MaterialExpressionObjectPositionWS, -1300, -100)
    col = custom(m, GRASS_COL, [("Pivot", pv, ""), ("VC", vc, ""), ("Mead", scalar(m, "Mead", 0.0, -1300, 100), ""),
                                ("Tint", vec(m, "Tint", (1, 1, 1, 1), -1300, 180), ""), ("Dry", scalar(m, "Dry", 0.0, -1300, 260), "")],
                 F4, -900, 0, desc="BR grass colour")
    vi = E(m, unreal.MaterialExpressionVertexInterpolator, -700, 0)
    MEL.connect_material_expressions(col, "", vi, "")
    rgb = E(m, unreal.MaterialExpressionComponentMask, -550, -40)
    for c_, v_ in (("r", True), ("g", True), ("b", True), ("a", False)):
        rgb.set_editor_property(c_, v_)
    MEL.connect_material_expressions(vi, "", rgb, "")
    aoc = E(m, unreal.MaterialExpressionComponentMask, -550, 60)
    for c_, v_ in (("r", False), ("g", False), ("b", False), ("a", True)):
        aoc.set_editor_property(c_, v_)
    MEL.connect_material_expressions(vi, "", aoc, "")
    col = rgb
    MEL.connect_material_property(rgb, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(aoc, "", MP.MP_AMBIENT_OCCLUSION)
    sss = op(m, unreal.MaterialExpressionMultiply, col, "", vec(m, "SubsurfaceTint", (0.8, 0.9, 0.45, 1), -800, 200), "", -500, 150)
    MEL.connect_material_property(sss, "", MP.MP_SUBSURFACE_COLOR)
    MEL.connect_material_property(scalar(m, "Roughness", 0.72, -500, 250), "", MP.MP_ROUGHNESS)
    MEL.connect_material_property(scalar(m, "Specular", 0.3, -500, 320), "", MP.MP_SPECULAR)
    x, y = -800, 500
    wpo = custom(m, GRASS_WPO, [("WPos", E(m, unreal.MaterialExpressionWorldPosition, x - 400, y), ""),
                                ("Pivot", E(m, unreal.MaterialExpressionObjectPositionWS, x - 400, y + 60), ""),
                                ("T", E(m, unreal.MaterialExpressionTime, x - 400, y + 120), ""),
                                ("Rnd", E(m, unreal.MaterialExpressionPerInstanceRandom, x - 400, y + 180), ""),
                                ("Wind", mpc_param(m, "WindDir", x - 400, y + 240), ""),
                                ("WSpd", mpc_param(m, "WindSpeed", x - 400, y + 300), ""),
                                ("Gust", mpc_param(m, "Gust", x - 400, y + 360), ""),
                                ("Cam", E(m, unreal.MaterialExpressionCameraPositionWS, x - 400, y + 420), ""),
                                ("Prm", vec(m, "GrassPrm", (0.25, 2000.0, 2500.0, 0.0), x - 400, y + 480), "RGBA")],
                 F3, x, y, desc="BR grass wind")
    MEL.connect_material_property(wpo, "", MP.MP_WORLD_POSITION_OFFSET)
    MEL.recompile_material(m)
    save(m)
    st = MEL.get_statistics(m)
    L("VEG2G M_BR_Grass vs=%s ps=%s" % (st.num_vertex_shader_instructions, st.num_pixel_shader_instructions))
    return m


def grass_mi(name, mead, dry, tint, bend, f0, f1):
    path = V2 + "/Grass/" + name
    mi = load(path)
    if mi is None:
        mi = AT.create_asset(name, GD, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, load(MAT + "/M_BR_Grass"))
    MEL.set_material_instance_scalar_parameter_value(mi, "Mead", mead)
    MEL.set_material_instance_scalar_parameter_value(mi, "Dry", dry)
    MEL.set_material_instance_vector_parameter_value(mi, "Tint", unreal.LinearColor(*tint))
    MEL.set_material_instance_vector_parameter_value(mi, "GrassPrm", unreal.LinearColor(bend, f0, f1, 0.35 if mead == 0.0 else 0.0))
    MEL.update_material_instance(mi)
    save(mi)
    return mi


# cull / fade per kind (cm): lawn tufts 0-22 m, meadow clumps 0-55 m, weeds 0-30 m
CULL = {"lawn": (1600, 2200), "meadow": (4200, 5500), "weed": (2200, 3000)}


def mesh_setup():
    out = {}
    for n in MESHES:
        if "reimport" in STEPS and eal.does_directory_exist(GD + "/" + n):
            eal.delete_directory(GD + "/" + n)
        sm = find_mesh(n)
        if sm is None:
            t = unreal.AssetImportTask()
            t.filename = HERE + "/meshes/%s.gltf" % n
            t.destination_path = GD
            t.automated = True
            t.replace_existing = True
            t.save = True
            AT.import_asset_tasks([t])
            sm = find_mesh(n)
        if sm is None:
            L("VEG2G WARN import failed %s" % n)
            continue
        kind = "lawn" if "lawn" in n else ("meadow" if "meadow" in n else "weed")
        f0, f1 = CULL[kind]
        mi = grass_mi("MI_V2_" + n, 1.0 if kind == "meadow" else (0.4 if kind == "weed" else 0.0), 0.0,
                      (1, 1, 1, 1), 0.25 if kind != "lawn" else 0.12, f0, f1)
        sm.set_material(0, mi)
        ns = sm.get_editor_property("nanite_settings")
        ns.set_editor_property("enabled", False)
        sm.set_editor_property("nanite_settings", ns)
        try:
            ESML.remove_collisions(sm)
        except Exception as ex:
            L("VEG2G collision %s" % ex)
        b = sm.get_bounding_box()
        save(sm)
        out[n] = sm
        L("VEG2G mesh %s tris=%d bounds z %.1f..%.1f" % (sm.get_path_name(), sm.get_num_triangles(0), b.min.z, b.max.z))
    return out


def pf(v):
    x = unreal.PerPlatformFloat()
    x.set_editor_property("default", float(v))
    return x


def pi(v):
    x = unreal.PerPlatformInt()
    x.set_editor_property("default", int(v))
    return x


def variety(sm, density, kind, smin, smax, shadow=False):
    gv = unreal.GrassVariety()
    gv.set_editor_property("grass_mesh", sm)
    gv.set_editor_property("grass_density", pf(density))
    try:
        q = gv.get_editor_property("grass_density_quality")
        q.set_editor_property("default", float(density))
        gv.set_editor_property("grass_density_quality", q)
    except Exception as ex:
        L("VEG2G quality density %s" % ex)
    f0, f1 = CULL[kind]
    gv.set_editor_property("start_cull_distance", pi(f1 - 200))
    gv.set_editor_property("end_cull_distance", pi(f1))
    for qn, v in (("start_cull_distance_quality", f1 - 200), ("end_cull_distance_quality", f1)):
        try:
            q = gv.get_editor_property(qn)
            q.set_editor_property("default", int(v))
            gv.set_editor_property(qn, q)
        except Exception as ex:
            L("VEG2G quality cull %s" % ex)
    gv.set_editor_property("scaling", unreal.GrassScaling.UNIFORM)
    fi = unreal.FloatInterval(); fi.set_editor_property("min", smin); fi.set_editor_property("max", smax)
    gv.set_editor_property("scale_x", fi)
    gv.set_editor_property("random_rotation", True)
    # NOT aligned: with the non-uniform landscape scale (near 25,25,4 / main 200,200,75) a tilted instance gets sheared
    # (blades stretched 6x into the sky)
    gv.set_editor_property("align_to_surface", False)
    gv.set_editor_property("use_grid", True)
    gv.set_editor_property("placement_jitter", 1.0)
    gv.set_editor_property("cast_dynamic_shadow", shadow)
    gv.set_editor_property("cast_contact_shadow", True)
    gv.set_editor_property("receives_decals", False)
    gv.set_editor_property("weight_attenuates_max_scale", True)
    gv.set_editor_property("keep_instance_buffer_cpu_copy", os.path.exists(HERE + "/grass_debug.flag"))
    gv.set_editor_property("max_scale_weight_attenuation", 0.6)
    return gv


def lgt(name, varieties):
    path = GD + "/" + name
    g = load(path)
    if g is None:
        g = AT.create_asset(name, GD, unreal.LandscapeGrassType, None)
    g.set_editor_property("grass_varieties", varieties)
    save(g)
    L("VEG2G lgt %s varieties=%d" % (path, len(varieties)))
    return g


# density = instances per 100 m^2 (UE GrassDensity: SqrtMaxInstances = sqrt(area_cm2 * density / 1e6))
DENS = {"lawn_a": 900.0, "lawn_b": 500.0, "meadow_a": 520.0, "meadow_b": 260.0, "weed": 40.0, "weed_gravel": 70.0}


def build_lgts(ms):
    out = {}
    out["Lawn"] = lgt("LGT_V2_Lawn", [variety(ms["grass_lawn_a"], DENS["lawn_a"], "lawn", 0.8, 1.3),
                                      variety(ms["grass_lawn_b"], DENS["lawn_b"], "lawn", 0.8, 1.4),
                                      variety(ms["grass_tuft_weed"], 12.0, "weed", 0.6, 1.1)])
    out["Meadow"] = lgt("LGT_V2_Meadow", [variety(ms["grass_meadow_a"], DENS["meadow_a"], "meadow", 0.8, 1.25),
                                          variety(ms["grass_meadow_b"], DENS["meadow_b"], "meadow", 0.8, 1.3),
                                          variety(ms["grass_tuft_weed"], DENS["weed"], "weed", 0.8, 1.3)])
    out["Weeds"] = lgt("LGT_V2_Weeds", [variety(ms["grass_tuft_weed"], DENS["weed_gravel"], "weed", 0.5, 1.1),
                                        variety(ms["grass_lawn_b"], 120.0, "lawn", 0.7, 1.2)])
    out["Forest"] = lgt("LGT_V2_Forest", [variety(ms["grass_meadow_a"], 60.0, "meadow", 0.6, 1.0),
                                          variety(ms["grass_tuft_weed"], 50.0, "weed", 0.7, 1.2)])
    peb = []
    for a in eal.list_assets("/Game/Range/Content/Dump/mm_meshes", recursive=True, include_folder=False):
        p_ = a.split(".")[0]
        nm = p_.split("/")[-1]
        if "/StaticMeshes/" in p_ and ("pebbles_Pebble" in nm or "namaqualand_ston" in nm or "stone_01_peb" in nm or "rock_09_peb" in nm):
            sm = load(p_)
            if isinstance(sm, unreal.StaticMesh):
                peb.append(sm)
    L("VEG2G pebble meshes %s" % [x.get_name() for x in peb])
    vs = []
    for i, sm in enumerate(peb[:8]):
        peb_ = "Pebble" in sm.get_name()
        v = variety(sm, 60.0 if peb_ else 15.0, "weed", 0.03 if peb_ else 0.6, 0.08 if peb_ else 1.2)
        v.set_editor_property("align_to_surface", False)
        vs.append(v)
    # the dumped Godot pebble / stone meshes came out floating and stretched as grass instances (their mesh-space pivots /
    # scales assume the Godot MultiMesh transforms); the Godot pebble scatter in Range_Veg already covers the gravel, so the
    # Gravel type stays empty (the landscape output pin is kept for a future gravel-weed / pebble mesh set)
    out["Gravel"] = lgt("LGT_V2_Gravel", [])
    return out


# ------------------------------------------------------------------ landscape material: weights + grass output
def add_grass_output(mat_path, lgts):
    m = load(mat_path)
    tex = {}
    for n in ("SN", "SM", "SF", "S2N", "S2M"):
        nm = {"SN": "splat_near", "SM": "splat_mid", "SF": "splat_far", "S2N": "splat2_near", "S2M": "splat2_mid"}[n]
        tex[n] = load("/Game/Imported/Range/Splat/" + nm)
    # remove a previous VEG2 grass section (re-runnable): the nodes carry desc "BR grass weights" / class LandscapeGrassOutput
    exprs = MEL.get_material_expressions(m)
    nrem = 0
    for e in list(exprs or []):
        if isinstance(e, unreal.MaterialExpressionLandscapeGrassOutput) or (isinstance(e, unreal.MaterialExpressionCustom) and e.get_editor_property("description") == "BR grass weights") \
                or (isinstance(e, (unreal.MaterialExpressionTextureObjectParameter, unreal.MaterialExpressionConstant)) and e.get_editor_property("desc") == "veg2"):
            MEL.delete_material_expression(m, e)
            nrem += 1
    X, Y = -1400, 1800
    ins = [("WPos", E(m, unreal.MaterialExpressionWorldPosition, X - 300, Y), "")]
    for i, n in enumerate(("SN", "SM", "SF", "S2N", "S2M")):
        to = E(m, unreal.MaterialExpressionTextureObjectParameter, X - 300, Y + 80 + i * 120)
        to.set_editor_property("parameter_name", "Tex_" + n)
        to.set_editor_property("texture", tex[n])
        to.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
        to.set_editor_property("desc", "veg2")
        ins.append((n, to, ""))
    hm = E(m, unreal.MaterialExpressionConstant, X - 300, Y + 700)
    hm.set_editor_property("r", 1.0 if mat_path.endswith("_Hole") else 0.0)
    hm.set_editor_property("desc", "veg2")
    ins.append(("HoleMat", hm, ""))
    cu = custom(m, GRASS_WEIGHTS, ins, F1, X, Y, [("Meadow", F1), ("Weeds", F1), ("Forest", F1), ("Gravel", F1)], "BR grass weights")
    go = E(m, unreal.MaterialExpressionLandscapeGrassOutput, X + 400, Y)
    gin = []
    for n in ("Lawn", "Meadow", "Weeds", "Forest", "Gravel"):
        gi = unreal.GrassInput()
        gi.set_editor_property("name", n)
        gi.set_editor_property("grass_type", lgts[n])
        gin.append(gi)
    go.set_editor_property("grass_types", gin)
    ok = [MEL.connect_material_expressions(cu, "", go, "Lawn")]
    for n in ("Meadow", "Weeds", "Forest", "Gravel"):
        ok.append(MEL.connect_material_expressions(cu, n, go, n))
    MEL.recompile_material(m)
    save(m)
    L("VEG2G landscape %s removed=%d connected=%s" % (mat_path, nrem, ok))


ms = {}
if "import" in STEPS or "lgt" in STEPS or "reimport" in STEPS:
    if "mat" in STEPS:
        build_grass_mat()
    ms = mesh_setup()
elif "mat" in STEPS:
    build_grass_mat()
lg = {}
if "lgt" in STEPS:
    lg = build_lgts(ms)
if "land" in STEPS:
    if not lg:
        lg = {n: load(GD + "/LGT_V2_" + n) for n in ("Lawn", "Meadow", "Weeds", "Forest", "Gravel")}
    add_grass_output(MAT + "/M_RangeLandscape", lg)
    add_grass_output(MAT + "/M_RangeLandscape_Hole", lg)
unreal.RangeTerrainEditorLibrary.finish_all_compilation()
L("VEG2G DONE")
