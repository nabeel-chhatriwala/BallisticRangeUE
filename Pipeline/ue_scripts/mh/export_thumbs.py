# W9 MHGEN: export the Core Data groom thumbnails to PNG (to choose hair / beard styles by eye). No content changes.
import os, unreal
OUT = r"C:\Users\confido_employee\ue_scripts\mh\out\thumbs"
os.makedirs(OUT, exist_ok=True)
ar = unreal.AssetRegistryHelpers.get_asset_registry()
ar.scan_paths_synchronous(["/MetaHumanCharacter/Optional/Grooms/Thumbnails"], True)
f = unreal.ARFilter(package_paths=["/MetaHumanCharacter/Optional/Grooms/Thumbnails"], recursive_paths=True)
n = 0
for a in ar.get_assets(f):
    nm = str(a.asset_name)
    if not any(k in nm for k in ("Hair", "Beard", "Mustache", "Goatee", "Eyebrows")):
        continue
    t = a.get_asset()
    task = unreal.AssetExportTask()
    task.object = t
    task.filename = os.path.join(OUT, nm + ".png")
    task.automated = True
    task.prompt = False
    task.replace_identical = True
    task.exporter = unreal.TextureExporterPNG()
    if unreal.Exporter.run_asset_export_task(task):
        n += 1
unreal.log("BRMH thumbs exported %d" % n)
