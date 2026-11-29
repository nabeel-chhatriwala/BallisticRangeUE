# W9 MHGEN exploration 03: GeometryScript round trip on a copy of the archetype face SKM (trim below a plane, write back).
import sys
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib
from mhlib import note, guard

mhlib.set_result_file("explore03.txt")
gs = sorted([n for n in dir(unreal) if "GeometryScript" in n])
note("gs classes", c=gs)
for n in gs:
    if n.startswith("GeometryScript_") or "Library" in n:
        k = getattr(unreal, n)
        ms = [m for m in dir(k) if not m.startswith("_") and m not in dir(unreal.Object)]
        if ms:
            note("gs %s" % n, m=ms)
EAL = unreal.EditorAssetLibrary
dst = "/Game/BRHumanMH/_dev/SKM_FaceTrimTest"
if EAL.does_asset_exist(dst):
    EAL.delete_asset(dst)
skm = EAL.duplicate_asset("/MetaHumanCharacter/Face/SKM_Face", dst)
note("dup", ok=skm is not None)
sub = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
nl = sub.get_lod_count(skm)
note("lods", n=nl, verts=[sub.get_num_verts(skm, i) for i in range(nl)])
dm = unreal.DynamicMesh()
o = unreal.GeometryScriptCopyMeshFromAssetOptions()
lod = unreal.GeometryScriptMeshReadLOD()
lod.lod_index = 0
r = guard(unreal.GeometryScript_AssetUtils.copy_mesh_from_skeletal_mesh, skm, dm, o, lod)
note("copy_from", r=str(r), tris=dm.get_triangle_count() if hasattr(dm, "get_triangle_count") else None,
     verts=dm.get_vertex_count() if hasattr(dm, "get_vertex_count") else None)
note("dm methods", m=[m for m in dir(dm) if not m.startswith("_")][:120])
note("DONE")
