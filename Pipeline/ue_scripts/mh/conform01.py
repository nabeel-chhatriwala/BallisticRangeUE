# W9 MHGEN experiment: conform a MetaHuman face to our BR (MakeHuman) head of a variant; measure where the result lands.
#   A: HEAD_ONLY auto-solve defaults   B: HEAD_ONLY, body solve off   C: set_body_joints(BR joints) then B   D: C + 2D landmarks
import sys, json, os
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib
from mhlib import note, step, guard

_ARGS = json.load(open(os.path.join(r"C:\Users\confido_employee\ue_scripts\mh\out", "args_conform01.json"))) if os.path.exists(os.path.join(r"C:\Users\confido_employee\ue_scripts\mh\out", "args_conform01.json")) else {}
V = _ARGS.get("variant", "m01h")
EXPS = _ARGS.get("exps", "A,B,C,D").split(",")
mhlib.set_result_file("conform01_%s.txt" % V)
S = mhlib.sub()
SRC = r"C:\Users\confido_employee\ue_scripts\mh\src\%s" % V
src = json.load(open(os.path.join(SRC, "head_skin.json")))
HV = [unreal.Vector3f(*v) for v in src["verts"]]
HI = [i for t in src["tris"] for i in t]
note("target", verts=len(HV), tris=len(HI) // 3, ring_c=src["ring_center"], eyes={k: v["center"] for k, v in src["eyes"].items()})
KEYOBJ = unreal.load_asset("/MetaHumanCharacter/Face/SKM_Face")


def measure(ch, tag):
    out = {"tag": tag}
    actor = guard(S.spawn_meta_human_actor, ch, True)
    if not actor:
        note("measure: no actor")
        return out
    comps = actor.get_components_by_class(unreal.SkeletalMeshComponent)
    for c in comps:
        skm = c.get_skeletal_mesh_asset() if hasattr(c, "get_skeletal_mesh_asset") else c.skeletal_mesh
        if skm is None:
            continue
        r = guard(S.get_mesh_data_for_conforming, skm)
        nm = c.get_name()
        bones = {}
        for b in ["root", "pelvis", "spine_04", "spine_05", "neck_01", "neck_02", "head", "FACIAL_C_FacialRoot", "FACIAL_L_Eye", "FACIAL_R_Eye"]:
            if c.get_bone_index(b) >= 0:
                t = c.get_socket_transform(b, unreal.RelativeTransformSpace.RTS_ACTOR)
                q = t.rotation
                bones[b] = [t.translation.x, t.translation.y, t.translation.z, q.x, q.y, q.z, q.w]
        info = {"mesh": skm.get_path_name(), "bones": bones, "nbones": c.get_num_bones(),
                "actor_tf": str(actor.get_actor_transform()), "comp_rel": str(c.get_relative_transform())}
        if r:
            info["n"] = len(r[0])
            info["bbox"] = mhlib.bbox(r[0])
            if len(r[0]) > 20000 and len(r[0]) < 40000:  # the face
                mhlib.dump_json("face_%s_%s.json" % (V, tag), {"verts": mhlib.vec_list(r[0]), "tris": list(r[1]), "bones": bones})
        out[nm] = info
        note("measure %s %s" % (tag, nm), **{k: v for k, v in info.items() if k != "bones"}, chain={k: [round(x, 2) for x in v[:3]] for k, v in bones.items()})
    actor.destroy_actor()
    return out


FACEW = {}


def conform(ch, body_iters=None, landmarks=None):
    m = unreal.ConformTargetMesh()
    m.target_parts_type = unreal.TargetPartsType.HEAD_ONLY
    m.head_vertices = HV
    m.head_vertex_indices = HI
    p = unreal.ConformTargetParams()
    p.conform_target_mesh = m
    p.auto_solve = True
    ss = p.body_conform_solve_settings
    ss.pipeline_name = "head_only"
    if body_iters is not None:
        ss.iterations = body_iters
    for k, v in FACEW.items():
        if isinstance(v, (list, tuple)):
            w = unreal.WeightSchedule(); w.start = v[0]; w.end = v[1]; w.curve = unreal.WeightScheduleCurve.STATIC if v[0] == v[1] else unreal.WeightScheduleCurve.LINEAR
            setattr(ss, k, w)
        else:
            setattr(ss, k, v)
    p.body_conform_solve_settings = ss
    if landmarks:
        p.curve_tracking_points = landmarks["curves"]
        p.camera_view_info = landmarks["view"]
        p.image_size = landmarks["size"]
    key = unreal.MetaHumanCharacterTargetMeshKey()
    key.head_mesh = KEYOBJ
    ok = guard(S.conform_to_target_meshes, ch, key, p)
    note("conform ok=%s" % ok)
    guard(S.commit_posed_state_as_a_pose, ch, key)
    guard(S.commit_face_state, ch)
    return ok


def br_body_joints():
    """MH body joint translations with the joints BR shares replaced by BR's (others keep their offset to the nearest BR ancestor)."""
    body = unreal.load_asset("/MetaHumanCharacter/Body/IdentityTemplate/SKM_Body")
    r = S.get_joints_for_body_conforming_from_template(body)
    arrs = [x for x in (r if isinstance(r, tuple) else [r]) if hasattr(x, "__len__") and not isinstance(x, str)]
    note("joints api", ret=[type(x).__name__ for x in (r if isinstance(r, tuple) else [r])])
    tr, rot = arrs[0], arrs[1]
    sk = body.skeleton
    pose = unreal.AnimPoseExtensions.get_reference_pose(sk)
    names = [str(n) for n in unreal.AnimPoseExtensions.get_bone_names(pose)]
    note("body joints", n_tr=len(tr), n_rot=len(rot), n_names=len(names), tr0=[[t.x, t.y, t.z] for t in tr[:10]], rot0=[[r.x, r.y, r.z] for r in rot[:10]])
    if len(names) != len(tr):
        return None, None
    BR = src["joints_all"]
    parents = {}
    for n in names:
        pn = unreal.AnimPoseExtensions.get_parent_bone_name(pose, n) if hasattr(unreal.AnimPoseExtensions, "get_parent_bone_name") else None
        parents[n] = str(pn) if pn else None
    newtr = []
    hits = 0
    for i, n in enumerate(names):
        if n in BR:
            newtr.append(unreal.Vector3f(*BR[n])); hits += 1
            continue
        a = parents.get(n)
        while a and a not in BR:
            a = parents.get(a)
        if a and a in BR:
            ai = names.index(a)
            d = [tr[i].x - tr[ai].x, tr[i].y - tr[ai].y, tr[i].z - tr[ai].z]
            newtr.append(unreal.Vector3f(BR[a][0] + d[0], BR[a][1] + d[1], BR[a][2] + d[2]))
        else:
            newtr.append(tr[i])
    note("br joints mapped", hits=hits, of=len(names))
    return newtr, rot


def landmarks_from_portrait():
    cam = json.load(open(os.path.join(SRC, "portrait_cam.json")))
    png = os.path.join(SRC, "portrait.png")
    r = guard(unreal.PromotedFrameUtils.get_promoted_frame_as_pixel_array_from_disk, png)
    if not r:
        return None
    size, pixels = r[0], r[1]
    res = guard(S.track_face_landmarks_from_image, pixels, size.x, size.y)
    if isinstance(res, tuple) and len(res) == 1:
        res = res[0]
    if not res:
        note("no landmarks")
        return None
    note("landmarks", curves=len(res), names=[str(k) for k in res.keys()][:40])
    vi = unreal.MinimalViewInfo()
    vi.location = unreal.Vector(*cam["location_ue"])
    vi.rotation = unreal.Rotator(roll=0.0, pitch=0.0, yaw=-90.0)
    vi.fov = cam["fov_deg"]
    vi.aspect_ratio = float(size.x) / float(size.y)
    vi.projection_mode = unreal.CameraProjectionMode.PERSPECTIVE
    return {"curves": res, "view": vi, "size": size}


results = {}
for ex in EXPS:
    step("exp " + ex)
    ch = mhlib.create_character("/Game/BRHumanMH/_dev", "MHC_%s_%s" % (V, ex))
    if not S.try_add_object_to_edit(ch):
        note("add failed"); continue
    try:
        results[ex + "_before"] = measure(ch, ex + "0") if ex == "A" else None
        if ex in ("C", "D"):
            tr, rot = guard(br_body_joints) or (None, None)
            if tr:
                ok = guard(S.set_body_joints, ch, tr, rot, False)
                note("set_body_joints ok=%s" % ok)
                guard(S.commit_body_state, ch)
                results[ex + "_joints"] = measure(ch, ex + "j")
        lm = guard(landmarks_from_portrait) if ex == "D" else None
        FACEW.clear()
        if ex == "E":
            FACEW.update(face_iterations=15, face_icp_weight=(100.0, 100.0), model_regularization=(2.0, 2.0), face_icp_search_tolerance=(20.0, 20.0))
        if ex == "F":
            FACEW.update(face_iterations=20, face_icp_weight=(150.0, 150.0), model_regularization=(0.5, 0.5), face_icp_search_tolerance=(20.0, 20.0), patch_smoothness=(0.5, 0.5))
        conform(ch, body_iters=None if ex in ("A", "E", "F") else 0, landmarks=lm)
        results[ex] = measure(ch, ex)
        unreal.EditorAssetLibrary.save_loaded_asset(ch, False)
    finally:
        S.remove_object_to_edit(ch)
mhlib.dump_json("conform01_%s.json" % V, results)
step(None)
note("DONE")
