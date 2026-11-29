# W9 MHGORE: MHGEN's MetaHuman face materials -> BR face materials + Config/BRData/Human/mh_skin.json.
import sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/mh_gore")
#
# RE-RUN WHENEVER MHGEN REGENERATES A FACE (idempotent; updates existing BR instances in place, never deletes files a running
# game may hold):  ~/.cache/ue_destruction/wave9/mhgore/run_convert.sh   (or: py.sh convert_mh_skin.py ...)
#
# For every variant in mh_faces.json (+ "default" = the engine archetype /MetaHumanCharacter/Face/SKM_Face with the engine's
# baked look-dev instances, a stand-in until MHGEN's faces exist):
#   - every material slot of the face mesh is classified: skin (head*), eyes (eyeLeft / eyeRight), other (left alone);
#   - its material instance chain is FLATTENED into one new instance of the BR copy of its base material
#     (M_BRMH_<base>: the MetaHuman master + MF_BRMH_FaceLayers / MF_BRMH_EyeLayers), all effective parameter values copied
#     (scalars, vectors, textures, static switches, subsurface profile override): the face looks exactly as MHGEN made it
#     until BLOOD / MHEXPR set the BR parameters;
#   - /Game/BRHumanMH/Materials/<variant>/MI_BRMH_<variant>_<slot>;
#   - mh_skin.json: { "variants": { v: { "materials": { slot: MI path } } }, "default": {...} }  (MHRIG applies it).
# Args (MHG_ARGS): mfs=1 (rebuild the layer functions), masters=1 (rebuild the BR masters), only=<v,v>, json=<out path>,
#                  faces=<mh_faces.json path>
import json
import os
import unreal
from mhg_common import *
import mhg_materials as MM

A = args()
scan_plugin()
FACES_JSON = A.get("faces", PROJ + "/Config/BRData/Human/mh_faces.json")
OUT_JSON = A.get("json", "C:/Users/confido_employee/ue_scripts/mh_gore/out/mh_skin.json")
ONLY = [x for x in A.get("only", "").split(",") if x]

if A.get("mfs") == "1" or not eal.does_asset_exist(MM.MF_FACE):
    MM.build_face_mf()
if A.get("mfs") == "1" or not eal.does_asset_exist(MM.MF_EYE):
    MM.build_eye_mf()
# a rebuilt layer function gets new input / output GUIDs: every caller loses its links and renders BLACK (W5 BLOODFX lesson)
# -> the masters are always rebuilt with the functions
REBUILD = A.get("masters") == "1" or A.get("mfs") == "1"
for stale in ("M_BRMH_M_skin_unified_baked", "M_BRMH_M_eye_eyeball_unified"):   # first-run names (05:05), unreferenced
    if eal.does_asset_exist(DIR + "/" + stale):
        log("delete stale %s: %s" % (stale, eal.delete_asset(DIR + "/" + stale)))
BUILT = set()


def classify(slot):
    s = slot.lower()
    if s.startswith("head") or "skin" in s:
        return "skin"
    if s.startswith("eyeleft") or s.startswith("eyeright") or s in ("eyes", "eye"):
        return "eye"
    return None


def br_base(base, kind):
    key = base.get_path_name()
    m = MM.brify_base(base, kind, rebuild=REBUILD and key not in BUILT)
    BUILT.add(key)
    return m


def copy_params(src, dst, base):
    n = {"s": 0, "v": 0, "t": 0, "sw": 0}
    if not isinstance(src, unreal.MaterialInstance):
        return n   # a plain base material: its defaults are the BR copy's defaults
    for name in MEL.get_scalar_parameter_names(base):
        try:
            v = MEL.get_material_instance_scalar_parameter_value(src, name)
            d = MEL.get_material_default_scalar_parameter_value(base, name)
            if abs(v - d) > 1e-7:
                MEL.set_material_instance_scalar_parameter_value(dst, name, v)
                n["s"] += 1
        except Exception as ex:
            log("scalar %s: %s" % (name, ex))
    for name in MEL.get_vector_parameter_names(base):
        try:
            v = MEL.get_material_instance_vector_parameter_value(src, name)
            d = MEL.get_material_default_vector_parameter_value(base, name)
            if (abs(v.r - d.r) + abs(v.g - d.g) + abs(v.b - d.b) + abs(v.a - d.a)) > 1e-7:
                MEL.set_material_instance_vector_parameter_value(dst, name, v)
                n["v"] += 1
        except Exception as ex:
            log("vector %s: %s" % (name, ex))
    for name in MEL.get_texture_parameter_names(base):
        try:
            v = MEL.get_material_instance_texture_parameter_value(src, name)
            d = MEL.get_material_default_texture_parameter_value(base, name)
            if v != d:
                MEL.set_material_instance_texture_parameter_value(dst, name, v)
                n["t"] += 1
        except Exception as ex:
            log("texture %s: %s" % (name, ex))
    for name in MEL.get_static_switch_parameter_names(base):
        try:
            v = MEL.get_material_instance_static_switch_parameter_value(src, name)
            d = MEL.get_material_default_static_switch_parameter_value(base, name)
            if v != d:
                MEL.set_material_instance_static_switch_parameter_value(dst, name, v)
                n["sw"] += 1
        except Exception as ex:
            log("switch %s: %s" % (name, ex))
    # subsurface profile override (MetaHuman instances may carry their own profile)
    for mi in chain(src):
        if isinstance(mi, unreal.MaterialInstance):
            try:
                if mi.get_editor_property("override_subsurface_profile"):
                    setp(dst, "override_subsurface_profile", True)
                    setp(dst, "subsurface_profile", mi.get_editor_property("subsurface_profile"))
                    break
            except Exception:
                break
    return n


def flatten(src, br, dest_dir, name):
    ensure_dir(dest_dir)
    p = dest_dir + "/" + name
    if eal.does_asset_exist(p):
        mi = eal.load_asset(p)
        MEL.clear_all_material_instance_parameters(mi)
    else:
        mi = AT.create_asset(name, dest_dir, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, br)
    n = copy_params(src, mi, base_of(src) or br)
    MEL.update_material_instance(mi)
    save(mi)
    return mi, n


clip = {}


def convert(variant, face_path, src_override=None):
    face = load(face_path)
    if not face or not isinstance(face, unreal.SkeletalMesh):
        log("variant %s: face %s missing" % (variant, face_path))
        return None
    out = {}
    clip.clear()
    dest = DIR + "/" + variant
    for sm in face.get_editor_property("materials"):
        slot = str(sm.get_editor_property("material_slot_name"))
        kind = classify(slot)
        src = (src_override or {}).get(slot) or sm.get_editor_property("material_interface")
        if isinstance(src, str):
            src = load(src)
        if not kind or not src:
            continue
        base = base_of(src)
        if not base:
            log("variant %s slot %s: no base material" % (variant, slot))
            continue
        br = br_base(base, kind)
        if not br:
            continue
        mi, n = flatten(src, br, dest, "MI_BRMH_%s_%s" % (variant, slot.replace("_shader_shader", "").replace("_shader", "")))
        out[slot] = mi.get_path_name()
        if kind == "skin":
            cm = MM.clip_master(br)
            if cm:
                ci, _ = flatten(src, cm, dest, "MI_BRMH_%s_%s_Clip" % (variant, slot.replace("_shader_shader", "").replace("_shader", "")))
                clip[slot] = ci.get_path_name()
        log("variant %s slot %s (%s): %s <- %s (base %s) params %s" % (variant, slot, kind, mi.get_name(), src.get_name(), base.get_name(), n))
    return out


result = {"_doc": "W9 MHGORE (writer): BR face material overrides per MetaHuman variant (BLOOD wound / blood layers, skin state BR_Pallor / "
                  "BR_Cyanosis / BR_Flush / BR_Sweat / BR_TearL / BR_TearR, eyes BR_EyeRed). MHRIG applies 'materials' (slot name -> "
                  "material instance) to the face mesh before creating its dynamic instances; variants without an entry use 'default' "
                  "only if their slot names match. Regenerate: ~/.cache/ue_destruction/wave9/mhgore/run_convert.sh (ue_scripts/mh_gore/convert_mh_skin.py).",
          "variants": {}, "default": {}}
# default: the engine archetype with the engine's baked look-dev instances (stand-in until MHGEN's faces exist)
LD = "/MetaHumanCharacter/Lookdev_UHM/Skin/Materials/Baked/"
arch = {"head_shader_shader": LD + "MI_Head_Baked_LOD0", "head_LOD1_shader_shader": LD + "MI_Head_Baked_LOD1",
        "head_LOD2_shader_shader": LD + "MI_Head_Baked_LOD2", "head_LOD3_shader_shader": LD + "MI_Head_Baked_LOD3",
        "head_LOD4_shader_shader": LD + "MI_Head_Baked_LOD4", "head_LOD57_shader_shader": LD + "MI_Head_Baked_LOD5to7",
        "eyeLeft_shader_shader": "/MetaHumanCharacter/Lookdev_UHM/Eye/Materials/Baked/MI_EyeL_Baked",
        "eyeRight_shader_shader": "/MetaHumanCharacter/Lookdev_UHM/Eye/Materials/Baked/MI_EyeR_Baked"}
if not ONLY or "default" in ONLY:
    d = convert("Archetype", "/MetaHumanCharacter/Face/SKM_Face", arch)
    if d:
        result["default"] = {"face": "/MetaHumanCharacter/Face/SKM_Face", "materials": d, "clip": dict(clip)}
faces = {}
try:
    with open(FACES_JSON) as fh:
        faces = json.load(fh).get("variants", {})
except Exception as ex:
    log("mh_faces.json not read (%s): only the default" % ex)
for v, e in faces.items():
    if v.startswith("_doc") or not isinstance(e, dict) or (ONLY and v not in ONLY):
        continue
    fp = e.get("face", "")
    if not fp:
        continue
    d = convert(v, fp, arch if fp.split(".")[0] == "/MetaHumanCharacter/Face/SKM_Face" else None)   # the archetype placeholder: look-dev instances
    if d:
        result["variants"][v] = {"face": fp, "materials": d, "clip": dict(clip)}
TUNING = {"_doc": "W9 MHGORE tunables (read at use time). gore.headPiecesMinVerts / blood.posMapMinVerts: the face LOD used for the "
                   "cranial-destruction pieces and for BLOOD's position map is the highest LOD with at least this many vertices (per-hit / "
                   "per-piece cost like the old head). blood.maskRes / posMapRes: the face's mask render targets / position map. orifices: "
                   "blood from the nose after a head wound and from a mouth corner after a lung wound (painted runs; delays are design values).",
          "gore": {"headPiecesMinVerts": 15000},
          "blood": {"maskRes": 512, "posMapRes": 1024, "posMapMinVerts": 15000},
          "orifices": {"enabled": True, "nose": True, "mouth": True, "noseDelayS": 1.2, "mouthDelayS": 3.0}}
result["tuning"] = TUNING
# keep entries of variants not converted in this run (only=...)
try:
    with open(OUT_JSON) as fh:
        old = json.load(fh)
    if isinstance(old.get("tuning"), dict):
        result["tuning"] = old["tuning"]   # hand-tuned values survive a re-run
    for v, e in old.get("variants", {}).items():
        result["variants"].setdefault(v, e)
    if not result["default"] and old.get("default"):
        result["default"] = old["default"]
except Exception:
    pass
os.makedirs(os.path.dirname(OUT_JSON), exist_ok=True)
with open(OUT_JSON, "w") as fh:
    json.dump(result, fh, indent=2)
log("convert DONE: default %d slots, variants %s; saved %d assets; json %s" % (len(result["default"].get("materials", {})), list(result["variants"].keys()),
                                                                             len(SAVED), OUT_JSON))
for s in STATS:
    log("STAT " + s)
