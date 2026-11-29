# W9 NECK: reference poses of SK_BRHuman and the mannequin skeleton of MM_Idle (local + component space) -> out/skel_ref.json
import unreal, json
OUT = r"C:\Users\confido_employee\ue_scripts\neck\out\skel_ref.json"
eal = unreal.EditorAssetLibrary
APE = unreal.AnimPoseExtensions
res = {}
anim = eal.load_asset("/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle")
for key, sk in (("br", eal.load_asset("/Game/BRHuman/Skeleton/SK_BRHuman")), ("manny", anim.get_editor_property("skeleton"))):
    pose = APE.get_reference_pose(sk)
    names = [str(n) for n in APE.get_bone_names(pose)]
    d = {"path": sk.get_path_name(), "bones": {}}
    for n in names:
        L = APE.get_ref_bone_pose(pose, n, unreal.AnimPoseSpaces.LOCAL)
        W = APE.get_ref_bone_pose(pose, n, unreal.AnimPoseSpaces.WORLD)
        par = str(APE.get_parent_bone_name(pose, n)) if hasattr(APE, "get_parent_bone_name") else ""
        d["bones"][n] = {"parent": par, "lq": [L.rotation.x, L.rotation.y, L.rotation.z, L.rotation.w], "lt": [L.translation.x, L.translation.y, L.translation.z],
                         "wq": [W.rotation.x, W.rotation.y, W.rotation.z, W.rotation.w], "wt": [W.translation.x, W.translation.y, W.translation.z]}
    d["order"] = names
    res[key] = d
    unreal.log("BRNECK skel %s %s %d bones" % (key, d["path"], len(names)))
json.dump(res, open(OUT, "w"), indent=0)
unreal.log("BRNECK skel done")
