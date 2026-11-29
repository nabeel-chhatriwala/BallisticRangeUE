import unreal
L=unreal.log
L("KAT probe FbxImportUI lod: %s"%[n for n in dir(unreal.FbxImportUI) if "lod" in n.lower() or "lo_d" in n.lower()])
L("KAT probe FbxStaticMeshImportData lod: %s"%[n for n in dir(unreal.FbxStaticMeshImportData) if "lod" in n.lower()])
sm=unreal.EditorAssetLibrary.load_asset("/Game/Melee/Katana/SM_Katana")
L("KAT probe tris lod0 %s verts %s"%(sm.get_num_triangles(0), sm.get_num_vertices(0)))
