# W14 KIT: import the shared prop GLBs (records/props_src.json, produced by blender/props_*.py) into /Game/BRMaps/Props/<Cat>/,
# rebuild their materials on the kit prop masters (Nanite / ISM usage flags set; MI names keep the destruction class token of
# the source material name), Nanite on (off for meshes with clear glass), complex-as-simple collision, and write
# records/props.json (mesh path, size in the placed frame, yaw offset) for kit.place_prop.
# Interchange maps Blender (x, y, z) -> UE (x, -y, z): a prop authored with length +X / front -Y in Blender ends up with
# length along UE X and its front toward UE +Y; kit.place_prop adds yaw_offset (180: front -> -Y; vehicles 0: nose stays +X).
import json, os, sys, time
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/kit")
import unreal
import kitlib as K

L, W = unreal.log, unreal.log_warning
eal, AT, MEL = K.eal, K.AT, K.MEL
SUB = unreal.StaticMeshEditorSubsystem()
HERE = K.HERE
SRC = json.load(open(HERE + "/records/props_src.json"))
RECP = HERE + "/records/props.json"
ARGS = json.load(open(HERE + "/_impp.json")) if os.path.exists(HERE + "/_impp.json") else {}
FORCE = bool(ARGS.get("force"))
ONLY = ARGS.get("only") or []
SKIP = ARGS.get("skip") or []
MATREC = json.load(open(HERE + "/records/materials.json"))
CATS = {"Vehicles": ("car_sedan", "car_estate", "car_suv", "van", "van_police", "van_isd", "coach", "sat_truck"),
        "Event": ("magnetometer", "screening_table", "press_riser", "market_stall", "event_tent", "pa_tower", "stage"),
        "Academy": ("floodlight_mast", "fence_panel", "gate_barrier")}
WHITE = "/Engine/EngineResources/WhiteSquareTexture"
MASK = "/Engine/EngineMaterials/DefaultDiffuse_TC_Masks"
FLATN = "/Engine/EngineMaterials/DefaultNormal"


_DLP = "C:/Users/confido_employee/ue_scripts/maps/kit/_deadline.json"
_DEADLINE = (json.load(open(_DLP)).get("import_deadline_epoch") or 1e18) if os.path.exists(_DLP) else 1e18

def cat_of(name):
    for c, names in CATS.items():
        if name in names:
            return c
    return "Street"


# ------------------------------------------------------------------------------------------------ masters
PROP_CODE = r"""
float3 bc = lerp(float3(1, 1, 1), BC.rgb, UseBaseTex) * Tint;
Rough = saturate(lerp(1.0, MR.g, UseMR) * Roughness);
Metal = saturate(lerp(1.0, MR.b, UseMR) * Metallic);
AO = lerp(1.0, OC.r, UseOcc);
NrmOut = normalize(lerp(float3(0, 0, 1), Nrm, NormalStrength));
Alpha = BC.a;
return bc;
"""


def _g():
    # small graph helper (same as build_materials.G, duplicated to keep this script standalone)
    class G:
        def __init__(self, m):
            self.m = m

        def n(self, cls, x, y, **props):
            e = MEL.create_material_expression(self.m, cls, x, y)
            for k, v in props.items():
                e.set_editor_property(k, v)
            return e

        def c(self, a, ao, b, bi):
            if not MEL.connect_material_expressions(a, ao, b, bi):
                W("KIT connect failed %s.%s -> %s" % (a.get_name(), ao, bi))

        def out(self, a, ao, prop):
            if not MEL.connect_material_property(a, ao, prop):
                W("KIT connect property failed %s.%s" % (a.get_name(), ao))
    return G


def master(name, masked=False, translucent=False):
    G = _g()
    folder = K.MATS + "/Master"
    path = folder + "/" + name
    m = K.load(path)
    if m is not None and not FORCE:
        return m
    if m is None:
        m = AT.create_asset(name, folder, unreal.Material, unreal.MaterialFactoryNew())
        K._cache[path] = m
    else:
        MEL.delete_all_material_expressions(m)
    for flag in ("used_with_nanite", "used_with_instanced_static_meshes"):
        try:
            m.set_editor_property(flag, True)
        except Exception as ex:
            W("KIT flag %s: %s" % (flag, ex))
    g = G(m)
    if translucent:
        m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
        m.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)
        tint = g.n(unreal.MaterialExpressionVectorParameter, -600, 0, parameter_name="Tint", default_value=unreal.LinearColor(0.02, 0.025, 0.03, 1))
        op = g.n(unreal.MaterialExpressionScalarParameter, -600, 200, parameter_name="Opacity", default_value=0.25)
        r = g.n(unreal.MaterialExpressionScalarParameter, -600, 300, parameter_name="Roughness", default_value=0.04)
        g.out(tint, "", unreal.MaterialProperty.MP_BASE_COLOR)
        g.out(op, "", unreal.MaterialProperty.MP_OPACITY)
        g.out(r, "", unreal.MaterialProperty.MP_ROUGHNESS)
        MEL.recompile_material(m)
        K.save(m)
        return m
    if masked:
        m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
        m.set_editor_property("two_sided", True)
    ST = unreal.MaterialSamplerType
    bc = g.n(unreal.MaterialExpressionTextureSampleParameter2D, -1200, -200, parameter_name="BaseColorTex", texture=K.load(WHITE),
             sampler_type=ST.SAMPLERTYPE_COLOR)
    # Match the TC_MASKS textures assigned by the prop importer. The sRGB white
    # texture used for base color cannot compile as a linear mask on SM6.
    mr = g.n(unreal.MaterialExpressionTextureSampleParameter2D, -1200, 100, parameter_name="MRTex", texture=K.load(MASK),
             sampler_type=ST.SAMPLERTYPE_MASKS)
    oc = g.n(unreal.MaterialExpressionTextureSampleParameter2D, -1200, 400, parameter_name="OcclusionTex", texture=K.load(MASK),
             sampler_type=ST.SAMPLERTYPE_MASKS)
    nm = g.n(unreal.MaterialExpressionTextureSampleParameter2D, -1200, 700, parameter_name="NormalTex", texture=K.load(FLATN),
             sampler_type=ST.SAMPLERTYPE_NORMAL)
    cu = g.n(unreal.MaterialExpressionCustom, -500, 200)
    cu.set_editor_property("code", PROP_CODE)
    cu.set_editor_property("description", "KitProp")
    cu.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    names = ["BC", "MR", "OC", "Nrm", "Tint", "UseBaseTex", "UseMR", "UseOcc", "Roughness", "Metallic", "NormalStrength"]
    ins = []
    for nme in names:
        ci = unreal.CustomInput(); ci.set_editor_property("input_name", nme); ins.append(ci)
    cu.set_editor_property("inputs", ins)
    outs = []
    F1, F3 = unreal.CustomMaterialOutputType.CMOT_FLOAT1, unreal.CustomMaterialOutputType.CMOT_FLOAT3
    for nme, ty in (("Rough", F1), ("Metal", F1), ("AO", F1), ("NrmOut", F3), ("Alpha", F1)):
        co = unreal.CustomOutput(); co.set_editor_property("output_name", nme); co.set_editor_property("output_type", ty); outs.append(co)
    cu.set_editor_property("additional_outputs", outs)
    g.c(bc, "RGBA", cu, "BC"); g.c(mr, "RGB", cu, "MR"); g.c(oc, "RGB", cu, "OC"); g.c(nm, "RGB", cu, "Nrm")
    tint = g.n(unreal.MaterialExpressionVectorParameter, -900, 900, parameter_name="Tint", default_value=unreal.LinearColor(1, 1, 1, 1))
    g.c(tint, "", cu, "Tint")
    y = 1000
    for nme, dv in (("UseBaseTex", 1.0), ("UseMR", 1.0), ("UseOcc", 0.0), ("Roughness", 1.0), ("Metallic", 1.0), ("NormalStrength", 1.0)):
        p = g.n(unreal.MaterialExpressionScalarParameter, -900, y, parameter_name=nme, default_value=dv)
        g.c(p, "", cu, nme)
        y += 70
    g.out(cu, "", unreal.MaterialProperty.MP_BASE_COLOR)
    g.out(cu, "Rough", unreal.MaterialProperty.MP_ROUGHNESS)
    g.out(cu, "Metal", unreal.MaterialProperty.MP_METALLIC)
    g.out(cu, "AO", unreal.MaterialProperty.MP_AMBIENT_OCCLUSION)
    g.out(cu, "NrmOut", unreal.MaterialProperty.MP_NORMAL)
    if masked:
        g.out(cu, "Alpha", unreal.MaterialProperty.MP_OPACITY_MASK)
    MEL.recompile_material(m)
    K.save(m)
    return m


# ------------------------------------------------------------------------------------------------ import
def gltf_params(src):
    t = {str(p.parameter_info.name): p.parameter_value for p in src.get_editor_property("texture_parameter_values")}
    s = {str(p.parameter_info.name): p.parameter_value for p in src.get_editor_property("scalar_parameter_values")}
    v = {str(p.parameter_info.name): p.parameter_value for p in src.get_editor_property("vector_parameter_values")}
    par = src.get_editor_property("parent")
    return t, s, v, (par.get_name() if par else "")


def keep_texture(t, dest_folder):
    """move an Interchange-imported texture out of the temp import folder (fix sRGB / compression for data maps)"""
    if t is None:
        return None
    p = t.get_path_name().split(".")[0]
    if p.startswith(dest_folder):
        return t
    newp = dest_folder + "/" + t.get_name()
    if not eal.does_asset_exist(newp):
        eal.rename_asset(p, newp)
    return eal.load_asset(newp)


def build_mi(prop, slot_name, src, m_opaque, m_masked, m_clear, m_lamp, folder, texfolder):
    low = slot_name.lower()
    if low.startswith("light_"):
        mi = K.make_mi("MI_Prop_%s_LampGlass" % prop, m_lamp, folder)
        return mi
    if low.startswith("glass_") and prop in ("bus_shelter",):
        return K.make_mi("MI_Prop_%s_GlassClear" % prop, m_clear, folder)
    tex, sc, vec, parent = gltf_params(src) if isinstance(src, unreal.MaterialInstance) else ({}, {}, {}, "")
    base = vec.get("BaseColorFactor")
    tint = [base.r, base.g, base.b, 1.0] if base else [1, 1, 1, 1]
    bct = keep_texture(tex.get("BaseColorTexture"), texfolder)
    mrt = keep_texture(tex.get("MetallicRoughnessTexture"), texfolder)
    nt = keep_texture(tex.get("NormalTexture"), texfolder)
    oct_ = keep_texture(tex.get("OcclusionTexture"), texfolder)
    for t_, srgb, comp in ((mrt, False, unreal.TextureCompressionSettings.TC_MASKS), (oct_, False, unreal.TextureCompressionSettings.TC_MASKS),
                           (nt, False, unreal.TextureCompressionSettings.TC_NORMALMAP)):
        if t_ is not None and (t_.get_editor_property("srgb") != srgb or t_.get_editor_property("compression_settings") != comp):
            t_.set_editor_property("srgb", srgb)
            t_.set_editor_property("compression_settings", comp)
            K.save(t_)
    for t_ in (bct,):
        if t_ is not None:
            K.save(t_)
    masked = "Mask" in parent or "Blend" in parent
    scal = {"UseBaseTex": 1.0 if bct else 0.0, "UseMR": 1.0 if mrt else 0.0, "UseOcc": 1.0 if oct_ else 0.0,
            "Roughness": sc.get("RoughnessFactor", 0.6), "Metallic": sc.get("MetallicFactor", 0.0),
            "NormalStrength": 1.0 if nt else 0.0}
    if low.startswith("glass_"):
        scal.update({"Roughness": 0.04, "Metallic": 0.0})
        tint = [min(tint[0], 0.03), min(tint[1], 0.035), min(tint[2], 0.04), 1.0]
    texs = {"BaseColorTex": bct, "MRTex": mrt, "NormalTex": nt, "OcclusionTex": oct_}
    texs = {k: v for k, v in texs.items() if v is not None}
    nm = "MI_Prop_%s_%s" % (prop, slot_name.split(".")[0])
    return K.make_mi(nm, m_masked if masked else m_opaque, folder, scalars=scal, vectors={"Tint": tint}, textures=texs)


def import_prop(name, e, masters):
    cat = cat_of(name)
    folder = K.PROPS + "/" + cat
    mname = "SM_Prop_%s" % name
    dest = folder + "/" + mname
    if eal.does_asset_exist(dest) and not FORCE:
        return None
    tmp = folder + "/_imp_" + name
    t = unreal.AssetImportTask()
    t.set_editor_property("filename", e["glb"].replace("/mnt/c/", "C:/"))
    t.set_editor_property("destination_path", tmp)
    t.set_editor_property("automated", True)
    t.set_editor_property("replace_existing", True)
    t.set_editor_property("save", False)
    AT.import_asset_tasks([t])
    paths = [p.split(".")[0] for p in t.get_editor_property("imported_object_paths")]
    sm = next((eal.load_asset(p) for p in paths if isinstance(eal.load_asset(p), unreal.StaticMesh)), None)
    if sm is None:
        W("KIT prop %s: no static mesh in %s" % (name, paths))
        return None
    texfolder = folder + "/Textures/" + name
    mats = list(sm.get_editor_property("static_materials"))
    has_clear = False
    for i, sl in enumerate(mats):
        slot = str(sl.get_editor_property("material_slot_name"))
        src = sl.get_editor_property("material_interface")
        mi = build_mi(name, slot, src, *masters, folder=folder + "/Materials", texfolder=texfolder)
        if slot.lower().startswith("glass_") and name == "bus_shelter":
            has_clear = True
        sl.set_editor_property("material_interface", mi)
        mats[i] = sl
    sm.set_editor_property("static_materials", mats)
    ns = sm.get_editor_property("nanite_settings")
    ns.enabled = not has_clear
    SUB.set_nanite_settings(sm, ns, True)
    bs = sm.get_editor_property("body_setup")
    if bs:
        bs.set_editor_property("collision_trace_flag", unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
    sm.modify()
    src_p = sm.get_path_name().split(".")[0]
    if eal.does_asset_exist(dest):
        eal.consolidate_assets(sm, [eal.load_asset(dest)])
    if not eal.does_asset_exist(dest):
        eal.rename_asset(src_p, dest)
    sm = eal.load_asset(dest)
    K.save(sm)
    # drop the rest of the temp import (Interchange MIs / leftover textures)
    for a in eal.list_assets(tmp, recursive=True, include_folder=False):
        eal.delete_asset(a.split(".")[0])
    if eal.does_directory_exist(tmp):
        eal.delete_directory(tmp)
    b = sm.get_bounding_box()
    ue_size = [round((b.max.x - b.min.x) / 100, 3), round((b.max.y - b.min.y) / 100, 3), round((b.max.z - b.min.z) / 100, 3)]
    veh = cat == "Vehicles"
    # placed frame: Interchange maps Blender (x, y, z) -> UE (x, -y, z) (verified 2026-12-11), so the length stays on x; furniture
    # (front -Y in Blender -> +Y in UE) turns 180 to face -Y, vehicles (nose +X) need no turn. x / y extents are unchanged.
    size = list(ue_size)
    return {"mesh": dest, "size": size, "yaw_offset": 0.0 if veh else 180.0, "ue_bbox": [[b.min.x / 100, b.min.y / 100, b.min.z / 100],
                                                                                        [b.max.x / 100, b.max.y / 100, b.max.z / 100]],
            "tris": e.get("tris"), "source": e.get("source"), "licence": e.get("licence"), "nanite": not has_clear}


def main():
    t0 = time.time()
    masters = (master("M_Kit_Prop"), master("M_Kit_PropMasked", masked=True), master("M_Kit_GlassClear", translucent=True),
               K.load(K.MATS + "/Master/M_Kit_Lamp"))
    rec = json.load(open(RECP)) if os.path.exists(RECP) else {}
    n = 0
    for name, e in sorted(SRC.items()):
        if time.time() > _DEADLINE:
            L("KIT import stopped at the deadline (resume with the next run)") if 'L' in globals() else unreal.log("KIT import stopped at the deadline")
            break
        if ONLY and name not in ONLY:
            continue
        if name in SKIP:
            continue
        if not FORCE and name in rec and eal.does_asset_exist(rec[name]["mesh"]):
            continue
        if not e.get("glb"):
            continue
        r = import_prop(name, e, masters)
        if r is None:
            continue
        rec[name] = r
        n += 1
        L("KIT prop %s -> %s size %s (%.0fs)" % (name, r["mesh"], r["size"], time.time() - t0))
        tmp = RECP + ".tmp"
        json.dump(rec, open(tmp, "w"), indent=1, sort_keys=True)
        os.replace(tmp, RECP)
    L("KIT PROPS DONE %d imported, %d recorded (%.0fs)" % (n, len(rec), time.time() - t0))


main()
