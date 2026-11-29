# W9 MHGEN: inspect an assembled face (LODs, slots, morphs, ABP, chain bones, grooms/bindings) and optionally test the
# seam trim on a duplicate.  args: out/args_inspect.json {"variant": "m01h", "trim_test": true}
import sys, json, os
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib, mhcore
from mhlib import note, guard

A = json.load(open(os.path.join(mhcore.OUT, "args_inspect.json")))
V = A["variant"]
mhlib.set_result_file("inspect_%s.txt" % V)
EAL = unreal.EditorAssetLibrary
root = "/Game/BRHumanMH/%s/MH_%s" % (V, V)
face_path = "%s/Face/SKM_MHC_%s_FaceMesh" % (root, V)
skm = unreal.load_asset(face_path)
sub = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
info = {"face": face_path}
nl = sub.get_lod_count(skm)
info["lods"] = nl
info["verts"] = [sub.get_num_verts(skm, i) for i in range(nl)]
info["morphs"] = len(skm.get_all_morph_target_names())
info["slots"] = [[str(m.material_slot_name), m.material_interface.get_path_name() if m.material_interface else None] for m in skm.materials]
info["pp_abp"] = str(guard(lambda: skm.get_editor_property("post_process_anim_blueprint")))
info["skeleton"] = skm.skeleton.get_path_name()
info["lod_settings"] = str(guard(lambda: skm.get_editor_property("lod_settings")))
ud = skm.get_editor_property("asset_user_data")
info["user_data"] = [x.get_class().get_name() for x in ud] if ud else []
pose = unreal.AnimPoseExtensions.get_reference_pose(skm.skeleton)
names = [str(n) for n in unreal.AnimPoseExtensions.get_bone_names(pose)]
info["bones"] = len(names)
chain = {}
for b in ["root", "pelvis", "spine_04", "spine_05", "neck_01", "neck_02", "head", "FACIAL_C_FacialRoot", "FACIAL_L_Eye", "FACIAL_R_Eye"]:
    if b in names:
        t = unreal.AnimPoseExtensions.get_ref_bone_pose(pose, b, unreal.AnimPoseSpaces.WORLD)
        chain[b] = [round(t.translation.x, 3), round(t.translation.y, 3), round(t.translation.z, 3)]
info["chain_ref"] = chain
r = guard(mhlib.sub().get_mesh_data_for_conforming, skm)
if r:
    info["lod0_bbox"] = mhlib.bbox(r[0])
    mhlib.dump_json("face_%s_built.json" % V, {"verts": mhlib.vec_list(r[0]), "tris": list(r[1])})
grooms = []
for p in EAL.list_assets(root + "/Grooms", recursive=False):
    a = unreal.load_asset(p)
    cls = a.get_class().get_name()
    g = {"path": p.split(".")[0], "class": cls}
    if cls == "GroomBindingAsset":
        g["target"] = str(guard(lambda: a.get_editor_property("target_skeletal_mesh").get_path_name()))
        g["groom"] = str(guard(lambda: a.get_editor_property("groom").get_path_name()))
    grooms.append(g)
info["grooms"] = [g for g in grooms if g["class"] != "StaticMesh"]
sizes = {}
note("INFO", **info)
mhlib.dump_json("inspect_%s.json" % V, info)
if A.get("trim_test"):
    import seam_trim
    dst = "/Game/BRHumanMH/_dev/SKM_TrimTest_%s" % V
    if EAL.does_asset_exist(dst):
        EAL.delete_asset(dst)
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    dup = tools.duplicate_asset("SKM_TrimTest_%s" % V, "/Game/BRHumanMH/_dev", skm)
    seam = json.load(open(os.path.join(mhcore.MH, "src", V, "seam.json")))
    rep = seam_trim.trim(dup, seam)
    note("TRIM", **rep)
    rd = guard(mhlib.sub().get_mesh_data_for_conforming, dup)
    if rd:
        mhlib.dump_json("face_%s_trimmed.json" % V, {"verts": mhlib.vec_list(rd[0]), "tris": list(rd[1])})
    EAL.save_loaded_asset(dup, False)
note("DONE")
