# W9 MHGORE: export a few MetaHuman look-dev textures to PNG / TGA for inspection (read-only on the assets).
import os
import unreal

OUT = "C:/Users/confido_employee/ue_scripts/mh_gore/out/tex"
os.makedirs(OUT, exist_ok=True)
unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous(["/MetaHumanCharacter"], True)
B = "/MetaHumanCharacter/Lookdev_UHM/Skin/Textures/"
names = [B + "T_SkinAccentRegions_001", B + "T_SkinAccentRegions_002", B + "Skin_Regions/T_region_face_wet_default",
         B + "Skin_Regions/T_region_face_A", B + "Skin_Regions/T_region_face_B", B + "Skin_Regions/T_region_face_C",
         B + "Skin_Regions/T_region_face_D", B + "Skin_Regions/T_region_face_E", B + "Skin_Regions/T_region_face_F",
         B + "Skin_Regions/T_region_face_G", B + "Skin_Regions/T_region_face_H", B + "Skin_Regions/T_shadows",
         "/MetaHumanCharacter/Lookdev_UHM/Eye/Textures/T_Veins_D", "/MetaHumanCharacter/Lookdev_UHM/Eye/Textures/T_EyeSclera_D"]
for n in names:
    t = unreal.load_object(None, n + "." + n.split("/")[-1])
    if not t:
        unreal.log("MHG tex missing " + n)
        continue
    task = unreal.AssetExportTask()
    task.object = t
    task.filename = OUT + "/" + n.split("/")[-1] + ".png"
    task.automated = True
    task.prompt = False
    task.replace_identical = True
    ok = unreal.Exporter.run_asset_export_task(task)
    if not ok:
        task.filename = OUT + "/" + n.split("/")[-1] + ".tga"
        ok = unreal.Exporter.run_asset_export_task(task)
    unreal.log("MHG tex %s -> %s %s (%dx%d, srgb %s, comp %s)" % (n, task.filename, ok, t.blueprint_get_size_x(), t.blueprint_get_size_y(),
                                                               t.get_editor_property("srgb"), t.get_editor_property("compression_settings")))
