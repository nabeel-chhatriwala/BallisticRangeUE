# W9 MHGEN: seam trim round-trip variants on duplicates of the built m01h face (vertex-count explosion check) + mesh ref chain
import sys, json, os
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib, mhcore, seam_trim
from mhlib import note, guard
mhlib.set_result_file("trim_test2.txt")
EAL = unreal.EditorAssetLibrary
V = "m01h"
src = unreal.load_asset("/Game/BRHumanMH/%s/MH_%s/Face/SKM_MHC_%s_FaceMesh" % (V, V, V))
sub = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
# mesh's own reference pose (component space) via a spawned component
w = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
act = unreal.get_editor_subsystem(unreal.EditorActorSubsystem).spawn_actor_from_class(unreal.SkeletalMeshActor, unreal.Vector(0, 0, 0))
c = act.skeletal_mesh_component
c.set_skeletal_mesh_asset(src)
ch = {}
for b in ["root", "pelvis", "spine_05", "neck_01", "neck_02", "head", "FACIAL_C_FacialRoot", "FACIAL_L_Eye", "FACIAL_R_Eye"]:
    t = c.get_socket_transform(b, unreal.RelativeTransformSpace.RTS_COMPONENT)
    ch[b] = [round(t.translation.x, 3), round(t.translation.y, 3), round(t.translation.z, 3)]
note("mesh ref chain", chain=ch)
act.destroy_actor()
seam = json.load(open(os.path.join(mhcore.MH, "src", V, "seam.json")))
tools = unreal.AssetToolsHelpers.get_asset_tools()
note("orig verts", v=[sub.get_num_verts(src, i) for i in range(sub.get_lod_count(src))])
for mode in ["readbuild", "recompute", "weld"]:
    dst = "/Game/BRHumanMH/_dev/SKM_TT_%s" % mode
    if EAL.does_asset_exist(dst):
        EAL.delete_asset(dst)
    dup = tools.duplicate_asset("SKM_TT_%s" % mode, "/Game/BRHumanMH/_dev", src)
    rep = guard(seam_trim.trim, dup, seam, mode=mode)
    note("mode %s" % mode, verts_after=rep["verts_after"] if rep else None)
note("DONE")
