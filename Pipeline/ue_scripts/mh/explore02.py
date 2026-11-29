# W9 MHGEN exploration 02: eye presets, mesh-editing APIs (GeometryScript / SkeletonModifier), SKM methods.
import sys
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib
from mhlib import note, guard

mhlib.set_result_file("explore02.txt")
ep = unreal.load_asset("/MetaHumanCharacter/Tools/EyePresets/EyePresets")
note("eyepresets", cls=ep.get_class().get_name() if ep else None)
if ep:
    for p in dir(ep):
        if p.startswith("_"):
            continue
        try:
            val = ep.get_editor_property(p)
            s = str(val)
            note("eyepreset prop %s" % p, v=s[:6000])
        except Exception:
            pass
note("skm methods", m=[m for m in dir(unreal.SkeletalMesh) if not m.startswith("_") and ("mesh" in m or "lod" in m or "morph" in m or "vertex" in m or "user_data" in m)])
for c in ["GeometryScript_AssetUtils", "GeometryScriptLibrary_MeshBasicEditFunctions", "GeometryScriptLibrary_MeshQueryFunctions",
          "GeometryScriptLibrary_MeshSelectionFunctions", "GeometryScriptLibrary_MeshBoneWeightFunctions", "SkeletonModifier",
          "SkeletalMeshEditorSubsystem", "GeometryScriptLibrary_MeshVertexColorFunctions", "GeometryScriptLibrary_MeshDeformFunctions"]:
    k = getattr(unreal, c, None)
    note("class %s" % c, present=k is not None, m=[m for m in dir(k) if not m.startswith("_")][:200] if k else None)
note("copy opts", o=[p for p in dir(unreal.GeometryScriptCopyMeshFromAssetOptions()) if not p.startswith("_")] if hasattr(unreal, "GeometryScriptCopyMeshFromAssetOptions") else None)
note("copy to opts", o=[p for p in dir(unreal.GeometryScriptCopyMeshToAssetOptions()) if not p.startswith("_")] if hasattr(unreal, "GeometryScriptCopyMeshToAssetOptions") else None)
skm = unreal.load_asset("/MetaHumanCharacter/Face/SKM_Face")
ud = guard(lambda: skm.get_editor_property("asset_user_data"))
note("SKM_Face user data", ud=[x.get_class().get_name() for x in ud] if ud else None)
note("SKM_Face pp abp", abp=str(guard(lambda: skm.get_editor_property("post_process_anim_blueprint"))),
     lodsettings=str(guard(lambda: skm.get_editor_property("lod_settings"))), lods=guard(lambda: skm.get_lod_num()) if hasattr(skm, "get_lod_num") else None)
note("DONE")
