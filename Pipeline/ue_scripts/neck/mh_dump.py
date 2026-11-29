# W9 NECK (MHGen, read-only): MetaHuman face LOD0 near the neck seam: positions, triangles, bone weights (by name)
import unreal, json, os, sys
OUT = r"C:\Users\confido_employee\ue_scripts\neck\out"
GS = unreal.GeometryScript_AssetUtils
Q = unreal.GeometryScript_MeshQueries
BW = unreal.GeometryScript_BoneWeights if hasattr(unreal, "GeometryScript_BoneWeights") else unreal.GeometryScript_MeshBoneWeights
L = unreal.GeometryScript_List
def pick(r, typ):
    if isinstance(r, typ): return r
    if isinstance(r, tuple):
        for x in r:
            if isinstance(x, typ): return x
    raise TypeError(repr(r))
log = []
A_ = json.load(open(os.path.join(OUT, "mh_dump_args.json")))
for V in A_["variants"]:
    skm = unreal.load_asset(("/Game/BRHumanNeck/%s/SKM_MHC_%s_FaceMesh" % (V, V)) if A_.get("scratch") else ("/Game/BRHumanMH/%s/MH_%s/Face/SKM_MHC_%s_FaceMesh" % (V, V, V)))
    seam = json.load(open(r"C:\Users\confido_employee\ue_scripts\mh\src\%s\seam.json" % V))
    c = seam["center"]; n = seam["normal"]
    sub = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
    dm = unreal.DynamicMesh()
    ro = unreal.GeometryScriptCopyMeshFromAssetOptions(); ro.apply_build_settings = False
    rl = unreal.GeometryScriptMeshReadLOD(); rl.lod_index = 0
    dm = pick(GS.copy_mesh_from_skeletal_mesh(skm, dm, ro, rl), unreal.DynamicMesh)
    P = [[v.x, v.y, v.z] for v in L.convert_vector_list_to_array(pick(Q.get_all_vertex_positions(dm, False), unreal.GeometryScriptVectorList))]
    T = [[t.x, t.y, t.z] for t in L.convert_triangle_list_to_array(pick(Q.get_all_triangle_indices(dm, False), unreal.GeometryScriptTriangleList))]
    names = []; parents = []
    try:
        r = BW.get_all_bones_info(dm)
        infos = r[1] if isinstance(r, tuple) else r
        names = [str(b.name) for b in infos]
        parents = [int(b.parent_index) for b in infos]
    except Exception as e:
        log.append("bones info %s: %s" % (V, e))
    band = {}
    prof = unreal.GeometryScriptBoneWeightProfile()
    for i, p in enumerate(P):
        h = sum((p[j] - c[j]) * n[j] for j in range(3))
        if h > 8.0:
            continue
        try:
            r = BW.get_vertex_bone_weights(dm, i, prof)
            ws = None; ok = None
            if isinstance(r, tuple):
                for x in r:
                    if isinstance(x, (list, unreal.Array)): ws = x
                    if isinstance(x, bool): ok = x
            band[i] = [[names[w.bone_index] if 0 <= w.bone_index < len(names) else w.bone_index, round(w.weight, 4)] for w in (ws or []) if w.weight > 1e-4]
        except Exception as e:
            log.append("w %s %d: %s" % (V, i, e)); break
    json.dump({"verts": P, "tris": T, "bones": names, "parents": parents, "band_weights": band, "lods": sub.get_lod_count(skm),
               "lod_verts": [sub.get_num_verts(skm, k) for k in range(sub.get_lod_count(skm))]}, open(os.path.join(OUT, ("mhface_scr_%s.json" if A_.get("scratch") else "mhface_%s.json") % V), "w"))
    unreal.log("BRNECK dump %s verts %d band %d bones %d lods %d" % (V, len(P), len(band), len(names), sub.get_lod_count(skm)))
json.dump(log, open(os.path.join(OUT, "mh_dump_log.json"), "w"))
unreal.log("BRNECK dump done %s" % log[:5])
