# HUMANASSET dev: import ue_assets_human/dev/rt0.fbx as a NEW skeletal mesh under /Game/BRHuman/_Dev and compare its
# reference pose with SK_Mannequin (positions cm, rotation angle deg). Only writes /Game/BRHuman/_Dev/**.
import unreal, json, math, os
L = unreal.log
unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX false")
SRC = r"C:\Users\confido_employee\ue_assets_human\dev\rt0.fbx"
DST = "/Game/BRHuman/_Dev"
t = unreal.AssetImportTask()
t.filename = SRC; t.destination_path = DST; t.destination_name = "SKM_RT0"
t.automated = True; t.replace_existing = True; t.save = True
o = unreal.FbxImportUI()
o.import_mesh = True; o.import_as_skeletal = True; o.import_animations = False; o.import_materials = False; o.import_textures = False
o.create_physics_asset = False
o.mesh_type_to_import = unreal.FBXImportType.FBXIT_SKELETAL_MESH
sm = o.skeletal_mesh_import_data
sm.set_editor_property("import_morph_targets", False)
sm.set_editor_property("update_skeleton_reference_pose", False)
sm.set_editor_property("use_t0_as_ref_pose", False)
sm.set_editor_property("convert_scene", True)
sm.set_editor_property("force_front_x_axis", False)
sm.set_editor_property("convert_scene_unit", False)
t.options = o
unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([t])
L("HUMANASSET RT imported: %s" % list(t.imported_object_paths))
eal = unreal.EditorAssetLibrary
def pose_of(skel):
    pose = unreal.AnimPoseExtensions.get_reference_pose(skel)
    r = {}
    for n in unreal.AnimPoseExtensions.get_bone_names(pose):
        w = unreal.AnimPoseExtensions.get_bone_pose(pose, n, unreal.AnimPoseSpaces.WORLD)
        r[str(n)] = w
    return r
mesh = None
for p in t.imported_object_paths:
    a = eal.load_asset(p)
    if isinstance(a, unreal.SkeletalMesh): mesh = a
sk_new = mesh.get_editor_property("skeleton")
A = pose_of(eal.load_asset("/Game/Characters/Mannequins/Meshes/SK_Mannequin")); B = pose_of(sk_new)
worst_t = (0, ""); worst_r = (0, ""); missing = [n for n in A if n not in B]; extra = [n for n in B if n not in A]
for n, wa in A.items():
    if n not in B: continue
    wb = B[n]
    dt = (wa.translation - wb.translation).length()
    qa, qb = wa.rotation, wb.rotation
    dot = abs(qa.x*qb.x + qa.y*qb.y + qa.z*qb.z + qa.w*qb.w)
    ang = math.degrees(2*math.acos(min(1.0, dot)))
    if dt > worst_t[0]: worst_t = (dt, n)
    if ang > worst_r[0]: worst_r = (ang, n)
L("HUMANASSET RT compare: bones mannequin=%d new=%d missing=%s extra=%s worst_dt=%.4f cm (%s) worst_rot=%.4f deg (%s)" % (len(A), len(B), missing[:8], extra[:8], worst_t[0], worst_t[1], worst_r[0], worst_r[1]))
def local_of(skel, names):
    pose = unreal.AnimPoseExtensions.get_reference_pose(skel)
    for n in names:
        l = unreal.AnimPoseExtensions.get_bone_pose(pose, n, unreal.AnimPoseSpaces.LOCAL)
        L("HUMANASSET RT LOCAL %s %s t=%s s=%s" % (skel.get_name(), n, l.translation, l.scale3d))
local_of(sk_new, ["root", "pelvis", "spine_01"])
old = eal.load_asset("/Game/BRHuman/Skeleton/SK_BRHuman")
if old: local_of(old, ["root", "pelvis", "spine_01"])
for n in ["root", "pelvis", "hand_l", "foot_r", "head"]:
    if n in B:
        w = B[n]; L("HUMANASSET RT %s new t=%s q=%s | ref t=%s q=%s" % (n, w.translation, w.rotation, A[n].translation, A[n].rotation))
