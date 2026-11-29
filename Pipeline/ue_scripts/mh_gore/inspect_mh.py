# W9 MHGORE: read-only inspection of the MetaHuman archetype face, its materials and the BR body skeleton.
# Writes C:/Users/confido_employee/ue_scripts/mh_gore/out/inspect_mh.json and logs "MHG ..." lines. Saves nothing.
import json
import os
import unreal

OUT = "C:/Users/confido_employee/ue_scripts/mh_gore/out"
os.makedirs(OUT, exist_ok=True)
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
R = {}


def L(s):
    unreal.log("MHG " + s)


def mat_chain(m):
    out = []
    x = m
    while x is not None:
        out.append(x.get_path_name())
        if isinstance(x, unreal.MaterialInstance):
            x = x.get_editor_property("parent")
        else:
            break
    return out


def base_info(bm):
    d = {"path": bm.get_path_name()}
    for k in ("blend_mode", "shading_model", "two_sided", "use_material_attributes", "used_with_skeletal_mesh", "used_with_morph_targets",
              "used_with_clothing", "used_with_hair_strands", "used_with_static_lighting", "tangent_space_normal", "material_domain",
              "subsurface_profile", "opacity_mask_clip_value", "used_with_virtual_heightfield_mesh", "is_blendable"):
        try:
            v = bm.get_editor_property(k)
            d[k] = v.get_path_name() if hasattr(v, "get_path_name") else str(v)
        except Exception as e:
            d[k] = "?"
    try:
        d["num_expressions"] = MEL.get_num_material_expressions(bm)
    except Exception:
        pass
    for nm, fn in (("scalars", MEL.get_scalar_parameter_names), ("vectors", MEL.get_vector_parameter_names),
                   ("textures", MEL.get_texture_parameter_names), ("switches", MEL.get_static_switch_parameter_names)):
        try:
            d[nm] = [str(x) for x in fn(bm)]
        except Exception as e:
            d[nm] = "err %s" % e
    props = {}
    for p in ("MP_BASE_COLOR", "MP_METALLIC", "MP_SPECULAR", "MP_ROUGHNESS", "MP_NORMAL", "MP_EMISSIVE_COLOR", "MP_OPACITY", "MP_OPACITY_MASK",
              "MP_SUBSURFACE_COLOR", "MP_AMBIENT_OCCLUSION", "MP_PIXEL_DEPTH_OFFSET", "MP_MATERIAL_ATTRIBUTES", "MP_FRONT_MATERIAL",
              "MP_WORLD_POSITION_OFFSET", "MP_TANGENT", "MP_CUSTOM_DATA0", "MP_CUSTOM_DATA1", "MP_SHADING_MODEL", "MP_ANISOTROPY", "MP_REFRACTION"):
        if not hasattr(unreal.MaterialProperty, p):
            continue
        L("  prop %s %s" % (bm.get_name(), p))
        try:
            n = MEL.get_material_property_input_node(bm, getattr(unreal.MaterialProperty, p))
            if n:
                props[p] = "%s (%s)" % (n.get_name(), n.get_class().get_name())
        except Exception:
            pass
    d["inputs"] = props
    return d


def mesh_info(path):
    m = unreal.load_object(None, path + "." + path.split("/")[-1])
    if not m or not isinstance(m, unreal.SkeletalMesh):
        L("missing / not a skeletal mesh " + path + " " + (m.get_class().get_name() if m else ""))
        return None
    d = {"path": path}
    try:
        d["lods"] = m.get_lod_num() if hasattr(m, "get_lod_num") else unreal.EditorSkeletalMeshLibrary.get_lod_count(m)
    except Exception:
        d["lods"] = "?"
    try:
        d["verts"] = [unreal.EditorSkeletalMeshLibrary.get_num_verts(m, i) for i in range(int(d["lods"]))]
    except Exception as e:
        d["verts"] = "err %s" % e
    mats = []
    for sm in m.get_editor_property("materials"):
        mi = sm.get_editor_property("material_interface")
        mats.append({"slot": str(sm.get_editor_property("material_slot_name")), "chain": mat_chain(mi) if mi else []})
    d["materials"] = mats
    try:
        d["morphs"] = len(m.get_all_morph_target_names())
    except Exception:
        d["morphs"] = "?"
    sk = m.get_editor_property("skeleton")
    d["skeleton"] = sk.get_path_name() if sk else None
    pa = m.get_editor_property("physics_asset")
    d["physics_asset"] = pa.get_path_name() if pa else None
    try:
        pp = m.get_editor_property("post_process_anim_blueprint")
        d["post_process_anim_bp"] = pp.get_path_name() if pp else None
    except Exception:
        pass
    # bones via the skeleton's reference pose helper (5.x: SkeletonModifier not needed)
    try:
        rs = unreal.SkeletalMeshEditorSubsystem
    except Exception:
        pass
    return d, m


try:
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous(["/MetaHumanCharacter"], True)
    L("scanned /MetaHumanCharacter")
except Exception as e:
    L("scan failed %s" % e)
R["cvars"] = {}
for cv in ("r.Substrate", "r.SkinCache.CompileShaders", "r.SkinCache.Mode", "r.MorphTarget.Mode"):
    try:
        R["cvars"][cv] = unreal.SystemLibrary.get_console_variable_int_value(cv)
    except Exception as e:
        R["cvars"][cv] = "err"

faces = {}
bases = {}
for p in ("/MetaHumanCharacter/Face/SKM_Face", "/MetaHumanCharacter/Face/SKM_Face_DNA"):
    r = mesh_info(p)
    if r:
        d, m = r
        faces[p] = d
        for mm in d["materials"]:
            if mm["chain"]:
                b = mm["chain"][-1]
                if b not in bases:
                    bm = unreal.load_object(None, b)
                    if bm and isinstance(bm, unreal.Material):
                        bases[b] = base_info(bm)
R["faces"] = faces
# look-dev masters even if unused by the archetype
for b in ("/MetaHumanCharacter/Lookdev_UHM/Skin/Materials/M_skin_unified.M_skin_unified",
          "/MetaHumanCharacter/Lookdev_UHM/Skin/Materials/M_skin_unified_baked.M_skin_unified_baked",
          "/MetaHumanCharacter/Lookdev_UHM/Eye/Materials/M_eye_eyeball_unified.M_eye_eyeball_unified",
          "/MetaHumanCharacter/Lookdev_UHM/Eye/Materials/M_eye_lacrimal_fluid_unified.M_eye_lacrimal_fluid_unified",
          "/MetaHumanCharacter/Lookdev_UHM/Eye/Materials/M_eye_occlusion_unified.M_eye_occlusion_unified"):
    if b not in bases:
        bm = unreal.load_object(None, b)
        if bm:
            bases[b] = base_info(bm)
R["bases"] = bases
# MIs in /MetaHumanCharacter/Materials and Lookdev (parents)
mis = {}
for folder in ("/MetaHumanCharacter/Materials", "/MetaHumanCharacter/Lookdev_UHM/Skin/Materials", "/MetaHumanCharacter/Lookdev_UHM/Eye/Materials",
               "/MetaHumanCharacter/Lookdev_UHM/Teeth", "/MetaHumanCharacter/BuildPipeline"):
    try:
        for a in eal.list_assets(folder, recursive=True, include_folder=False):
            o = None
            if a.split(".")[-1].startswith("MI_") or "/MI_" in a:
                o = eal.load_asset(a)
            if o and isinstance(o, unreal.MaterialInstance):
                mis[a] = mat_chain(o)[1:]
    except Exception as e:
        L("list %s: %s" % (folder, e))
R["mis"] = mis
# build pipeline assets
try:
    R["buildpipeline"] = eal.list_assets("/MetaHumanCharacter/BuildPipeline", recursive=True, include_folder=False)
except Exception:
    pass
# BR body + head (m01h) for comparison
for p in ("/Game/BRHuman2/m01h/SKM_BRH_m01h_torso", "/Game/BRHuman3/m01h/SKM_BRH_m01h_head"):
    r = mesh_info(p)
    if r:
        R.setdefault("br", {})[p] = r[0]
# optional data present?
R["optional_data"] = os.path.isdir("C:/Program Files/Epic Games/UE_5.8/Engine/Plugins/MetaHuman/MetaHumanCharacter/Content/Optional")
# BRHumanMH content so far
try:
    R["brhumanmh"] = eal.list_assets("/Game/BRHumanMH", recursive=True, include_folder=False)
except Exception:
    R["brhumanmh"] = []
with open(OUT + "/inspect_mh.json", "w") as f:
    json.dump(R, f, indent=1, default=lambda o: [str(x) for x in o] if hasattr(o, "__iter__") else str(o))
L("inspect done: %d faces, %d bases, %d MIs" % (len(faces), len(bases), len(mis)))
