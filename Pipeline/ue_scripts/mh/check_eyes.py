# W9 MHGEN: per face, the reference-pose eye joints vs the eyeball geometry centroid (rig sanity), and groom/cards materials.
import sys, json, os
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib
from mhlib import note, guard
mhlib.set_result_file("check_eyes.txt")
GS = unreal.GeometryScript_AssetUtils; Q = unreal.GeometryScript_MeshQueries; L = unreal.GeometryScript_List
EAL = unreal.EditorAssetLibrary


def pick(r, typ):
    if isinstance(r, typ):
        return r
    for x in (r if isinstance(r, tuple) else ()):
        if isinstance(x, typ):
            return x


out = {}
for v in ["m01h", "f01h", "f03h", "m04h", "m02", "f02", "m03"]:
    skm = unreal.load_asset("/Game/BRHumanMH/%s/MH_%s/Face/SKM_MHC_%s_FaceMesh" % (v, v, v))
    act = unreal.get_editor_subsystem(unreal.EditorActorSubsystem).spawn_actor_from_class(unreal.SkeletalMeshActor, unreal.Vector(0, 0, 0))
    c = act.skeletal_mesh_component; c.set_skeletal_mesh_asset(skm)
    j = {}
    for b in ["FACIAL_L_Eye", "FACIAL_R_Eye", "head", "FACIAL_C_FacialRoot"]:
        t = c.get_socket_transform(b, unreal.RelativeTransformSpace.RTS_COMPONENT); j[b] = [round(t.translation.x, 2), round(t.translation.y, 2), round(t.translation.z, 2)]
    act.destroy_actor()
    dm = unreal.DynamicMesh(); rl = unreal.GeometryScriptMeshReadLOD(); rl.lod_index = 0
    dm = pick(GS.copy_mesh_from_skeletal_mesh(skm, dm, unreal.GeometryScriptCopyMeshFromAssetOptions(), rl), unreal.DynamicMesh)
    mats = [str(m.material_slot_name) for m in skm.materials]
    P = [[p.x, p.y, p.z] for p in L.convert_vector_list_to_array(pick(Q.get_all_vertex_positions(dm, False), unreal.GeometryScriptVectorList))]
    T = [[t.x, t.y, t.z] for t in L.convert_triangle_list_to_array(pick(Q.get_all_triangle_indices(dm, False), unreal.GeometryScriptTriangleList))]
    mid = L.convert_index_list_to_array(pick(unreal.GeometryScript_Materials.get_all_triangle_material_i_ds(dm), unreal.GeometryScriptIndexList))
    cent = {}
    for slot in ("eyeLeft_shader_shader", "eyeRight_shader_shader", "head_LOD1_shader_shader"):
        if slot not in mats:
            continue
        k = mats.index(slot)
        vs = set()
        for ti, m in enumerate(mid):
            if m == k:
                vs.update(T[ti])
        if vs:
            cent[slot] = [round(sum(P[i][a] for i in vs) / len(vs), 2) for a in range(3)] + [len(vs)]
    # groom cards material params
    gm = {}
    for p in EAL.list_assets("/Game/BRHumanMH/%s/MH_%s/Grooms" % (v, v), recursive=False):
        a = unreal.load_asset(p)
        if a.get_class().get_name() == "MaterialInstanceConstant":
            sp = {str(x.parameter_info.name): round(x.parameter_value, 3) for x in a.get_editor_property("scalar_parameter_values")}
            tp = {str(x.parameter_info.name): (x.parameter_value.get_path_name() if x.parameter_value else None) for x in a.get_editor_property("texture_parameter_values")}
            gm[p.split("/")[-1].split(".")[0]] = {"parent": a.get_editor_property("parent").get_path_name() if a.get_editor_property("parent") else None, "scalars": sp, "textures": tp}
    out[v] = {"joints": j, "centroids": cent, "groom_mis": gm}
    note(v, joints=j, centroids=cent)
mhlib.dump_json("check_eyes.json", out)
note("DONE")
