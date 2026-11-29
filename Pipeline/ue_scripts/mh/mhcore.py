# W9 MHGEN core steps used by the pipeline scripts (run inside MHGen).
import json, os
import unreal
import mhlib
from mhlib import note, guard

MH = r"C:\Users\confido_employee\ue_scripts\mh"
OUT = os.path.join(MH, "out")
CHAIN = ["root", "pelvis", "spine_04", "spine_05", "neck_01", "neck_02", "head", "FACIAL_C_FacialRoot", "FACIAL_L_Eye", "FACIAL_R_Eye"]


def load_src(v):
    return json.load(open(os.path.join(MH, "src", v, "head_skin.json")))


def measure(S, ch, v, tag, dump=True):
    """Spawn the editor actor, dump the face mesh LOD0 (verts/tris) + chain bones; returns {comp: info}."""
    out = {}
    actor = guard(S.spawn_meta_human_actor, ch, True)
    if not actor:
        note("measure: no actor")
        return out
    for c in actor.get_components_by_class(unreal.SkeletalMeshComponent):
        skm = c.get_skeletal_mesh_asset() if hasattr(c, "get_skeletal_mesh_asset") else c.skeletal_mesh
        if skm is None:
            continue
        bones = {}
        for b in CHAIN:
            if c.get_bone_index(b) >= 0:
                t = c.get_socket_transform(b, unreal.RelativeTransformSpace.RTS_ACTOR)
                q = t.rotation
                bones[b] = [t.translation.x, t.translation.y, t.translation.z, q.x, q.y, q.z, q.w]
        r = guard(S.get_mesh_data_for_conforming, skm)
        info = {"nbones": c.get_num_bones(), "n": len(r[0]) if r else 0, "bbox": mhlib.bbox(r[0]) if r else None}
        if r and 20000 < len(r[0]) < 40000 and dump:
            mhlib.dump_json("face_%s_%s.json" % (v, tag), {"verts": mhlib.vec_list(r[0]), "tris": list(r[1]), "bones": bones})
        out[c.get_name()] = info
        note("measure %s %s" % (tag, c.get_name()), n=info["n"], bbox=info["bbox"],
             chain={k: [round(x, 2) for x in b_[:3]] for k, b_ in bones.items()})
    actor.destroy_actor()
    return out


def br_body_joints(S, src):
    """MH body joint translations (component space) with BR's joints where the names match; other MH joints keep their
    offset to the nearest ancestor that BR has. Rotations = archetype (BR's bone orientations differ; MHRIG copies the
    body pose as a delta from the reference pose, so only positions matter)."""
    body = unreal.load_asset("/MetaHumanCharacter/Body/IdentityTemplate/SKM_Body")
    r = S.get_joints_for_body_conforming_from_template(body)
    arrs = [x for x in r if hasattr(x, "__len__") and not isinstance(x, str)]
    tr, rot = arrs[0], arrs[1]
    pose = unreal.AnimPoseExtensions.get_reference_pose(body.skeleton)
    names = [str(n) for n in unreal.AnimPoseExtensions.get_bone_names(pose)]
    BR = src["joints_all"]
    shared = [i for i, n in enumerate(names) if n in BR]
    newtr, hits = [], 0
    for i, n in enumerate(names):
        if n in BR:
            newtr.append(unreal.Vector3f(*BR[n])); hits += 1
            continue
        # helper joint: keep its MH offset to the closest (in the archetype) joint that BR has
        ai = min(shared, key=lambda k: (tr[k].x - tr[i].x) ** 2 + (tr[k].y - tr[i].y) ** 2 + (tr[k].z - tr[i].z) ** 2)
        a = names[ai]
        newtr.append(unreal.Vector3f(BR[a][0] + tr[i].x - tr[ai].x, BR[a][1] + tr[i].y - tr[ai].y, BR[a][2] + tr[i].z - tr[ai].z))
    note("br joints mapped", hits=hits, of=len(names))
    return newtr, rot


def set_br_joints(S, ch, src):
    tr, rot = br_body_joints(S, src)
    ok = guard(S.set_body_joints, ch, tr, rot, False)
    guard(S.commit_body_state, ch)
    note("set_body_joints ok=%s" % ok)
    return ok


def fit_vertices(S, ch, head_verts, align="SCALING_ROTATION_TRANSLATION", adapt_neck=True):
    p = unreal.MetaHumanCharacterFitToVerticesParams()
    o = unreal.FitToTargetOptions()
    o.alignment_options = getattr(type(o.alignment_options), align)
    o.adapt_neck = adapt_neck
    o.disable_high_frequency_delta = True
    p.options = o
    p.head_vertices = [unreal.Vector(*v) for v in head_verts]
    ok = guard(S.fit_state_to_target_vertices, ch, p)
    note("fit_state_to_target_vertices align=%s ok=%s" % (align, ok))
    guard(S.commit_face_state, ch)
    return ok
