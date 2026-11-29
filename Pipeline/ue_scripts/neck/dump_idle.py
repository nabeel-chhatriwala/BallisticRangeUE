# W9 NECK: MM_Idle local bone transforms at a few times -> out/idle_pose.json (read-only)
import unreal, json
OUT = r"C:\Users\confido_employee\ue_scripts\neck\out\idle_pose.json"
eal = unreal.EditorAssetLibrary
anim = eal.load_asset("/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle")
AL = unreal.AnimationLibrary
names = [str(n) for n in AL.get_animation_track_names(anim)] if hasattr(AL, "get_animation_track_names") else []
unreal.log("BRNECK tracks %d" % len(names))
res = {"tracks": names, "length": AL.get_sequence_length(anim) if hasattr(AL, "get_sequence_length") else None, "poses": {}}
for t in (0.0, 0.5, 1.0, 2.0):
    d = {}
    for n in names:
        try:
            tr = AL.get_bone_pose_for_time(anim, n, t, False)
        except Exception as e:
            d[n] = str(e); continue
        q = tr.rotation; p = tr.translation
        d[n] = {"q": [q.x, q.y, q.z, q.w], "t": [p.x, p.y, p.z]}
    res["poses"][str(t)] = d
sk = eal.load_asset("/Game/BRHuman/Skeleton/SK_BRHuman")
res["skeleton"] = str(sk)
try:
    res["retarget"] = {}
    for n in ["root", "pelvis", "spine_05", "neck_01", "neck_02", "head", "clavicle_l"]:
        res["retarget"][n] = str(sk.get_bone_translation_retargeting_mode(n)) if hasattr(sk, "get_bone_translation_retargeting_mode") else "n/a"
except Exception as e:
    res["retarget"] = str(e)
json.dump(res, open(OUT, "w"), indent=0)
unreal.log("BRNECK idle done")
