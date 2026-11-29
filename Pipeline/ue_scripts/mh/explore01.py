# W9 MHGEN exploration 01: API surface, archetype skeletons, face model sizes (no saves outside /Game/BRHumanMH/_dev).
import sys
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib
from mhlib import note, step

mhlib.set_result_file("explore01.txt")
s = mhlib.sub()
note("subsystem methods", m=[m for m in dir(s) if not m.startswith("_")])
note("export lib", m=[m for m in dir(unreal.MetaHumanCharacterExportBlueprintLibrary) if not m.startswith("_")])
for en in ["MetaHumanCharacterTemplateType", "MetaHumanDefaultPipelineType", "MetaHumanQualityLevel", "MetaHumanRigType",
           "TargetPartsType", "MetaHumanCharacterSkinPreviewMaterial", "MetaHumanBodyType", "EyesIrisPattern",
           "MetaHumanCharacterFrecklesMask", "MetaHumanCharacterEyelashesType"]:
    e = getattr(unreal, en, None)
    note("enum " + en, v=[x for x in dir(e) if x.isupper()] if e else None)
for st in ["MetaHumanCharacterSkinProperties", "MetaHumanCharacterEyesSettings", "MetaHumanCharacterHeadModelSettings",
           "MetaHumanCharacterMakeupSettings", "MetaHumanCharacterEyelashesProperties", "MetaHumanCharacterSkinSettings",
           "MetaHumanCharacterEyeProperties", "MetaHumanCharacterTeethProperties", "MetaHumanCharacterFaceEvaluationSettings"]:
    t = getattr(unreal, st, None)
    if t:
        try:
            o = t()
            note("struct " + st, props=[p for p in dir(o) if not p.startswith("_") and not callable(getattr(o, p, None))])
        except Exception as e:
            note("struct " + st + " err %r" % e)


def skel_dump(path):
    skm = unreal.load_asset(path)
    if skm is None:
        note("missing " + path)
        return None
    sk = skm.skeleton
    pose = unreal.AnimPoseExtensions.get_reference_pose(sk)
    names = unreal.AnimPoseExtensions.get_bone_names(pose)
    out = {}
    for n in names:
        t = unreal.AnimPoseExtensions.get_ref_bone_pose(pose, n, unreal.AnimPoseSpaces.WORLD)
        out[str(n)] = [t.translation.x, t.translation.y, t.translation.z, t.rotation.x, t.rotation.y, t.rotation.z, t.rotation.w]
    note("skel %s bones=%d" % (path, len(names)), first=[str(n) for n in names[:40]],
         chain={k: out.get(k) for k in ["root", "pelvis", "spine_04", "spine_05", "neck_01", "neck_02", "head", "FACIAL_C_FacialRoot"]})
    return out


step("archetypes")
faces = {}
for p in ["/MetaHumanCharacter/Face/SKM_Face", "/MetaHumanCharacter/Body/IdentityTemplate/SKM_Body"]:
    d = mhlib.guard(skel_dump, p)
    if d:
        faces[p] = d
    m = unreal.load_asset(p)
    if m:
        r = mhlib.guard(s.get_mesh_data_for_conforming, m)
        if r:
            v, idx = r[0], r[1]
            note("meshdata %s verts=%d tris=%d" % (p, len(v), len(idx) // 3), bbox=mhlib.bbox(v))
        note("lods %s" % p, n=m.get_lod_num() if hasattr(m, "get_lod_num") else None,
             mats=[str(x.material_slot_name) for x in m.materials],
             morphs=len(m.get_all_morph_target_names()) if hasattr(m, "get_all_morph_target_names") else None)
mhlib.dump_json("archetype_skel.json", faces)
for p in ["/MetaHumanCharacter/Face/ABP_Face_PostProcess", "/MetaHumanCharacter/Face/Face_LODSettings_Medium",
          "/MetaHumanCharacter/Face/SKM_Face_DNA", "/MetaHumanCharacter/BuildPipeline/BP_DefaultLegacyPipeline_High"]:
    a = unreal.load_asset(p)
    note("asset %s -> %s" % (p, a.get_class().get_name() if a else None))

step("character")
ch = mhlib.create_character("/Game/BRHumanMH/_dev", "MHC_probe")
note("created", c=str(ch))
ok = s.try_add_object_to_edit(ch)
note("try_add", ok=ok)
if ok:
    note("char props", template=str(ch.get_editor_property("template_type")),
         rig=str(mhlib.guard(lambda: s.can_build_meta_human(ch, True))))
    lm = mhlib.guard(s.get_face_landmarks, ch)
    note("landmarks", n=len(lm) if lm else None, sample=mhlib.vec_list(lm[:5]) if lm else None)
    co = mhlib.guard(s.get_face_model_coefficients, ch)
    note("coeffs", n=len(co) if co else None)
    bc = mhlib.guard(s.get_body_constraints, ch)
    note("body constraints", n=len(bc) if bc else None,
         names=[(str(c.name), round(c.target_measurement, 1), c.is_active) for c in bc][:60] if bc else None)
    pc = mhlib.guard(s.get_preview_collection, ch)
    note("preview collection", c=str(pc))
    ks = mhlib.guard(s.get_preset_body_key_points, ch)
    note("preset body keypoints", n=len(ks) if ks else None)
    ss = ch.get_editor_property("skin_settings")
    note("skin settings", u=ss.skin.u, v=ss.skin.v, face_tex=ss.skin.face_texture_index, body_tex=ss.skin.body_texture_index)
    es = ch.get_editor_property("eyes_settings")
    note("eyes", e=str(es))
    s.remove_object_to_edit(ch)
unreal.EditorAssetLibrary.delete_asset("/Game/BRHumanMH/_dev/MHC_probe")
step(None)
note("DONE")
