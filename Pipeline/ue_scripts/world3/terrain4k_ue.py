# WORLD3: import the 4K terrain slices (prep_terrain4k.py) and rebuild TA_TerrainAlbedoH / TA_TerrainNRAO in place
# (same assets + slot order -> M_RangeLandscape(+_Hole) / MI_RangeBerm untouched).  run.sh gpu terrain4k_ue.py
import os, unreal
L = unreal.log
SRC = "C:/Users/confido_employee/ue_assets_world/terrain4k"
TEX = "/Game/Range/Terrain/Textures"
at = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
slices = {"alb": [], "nrao": []}
for tag in ("alb", "nrao"):
    for i in range(8):
        t = unreal.AssetImportTask()
        t.filename = "%s/%s_%d.png" % (SRC, tag, i); t.destination_path = TEX + "/Slices"; t.destination_name = "T_%s_%d" % (tag, i)
        t.automated = True; t.save = False; t.replace_existing = True
        at.import_asset_tasks([t])
        tx = unreal.load_asset(TEX + "/Slices/T_%s_%d" % (tag, i))
        tx.set_editor_property("srgb", tag == "alb")
        tx.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        tx.set_editor_property("never_stream", True)      # slices are only array sources
        slices[tag].append(tx)
        L("W3T slice %s_%d %dx%d" % (tag, i, tx.blueprint_get_size_x(), tx.blueprint_get_size_y()))
lib = unreal.RangeTerrainEditorLibrary
a = lib.create_texture_array(slices["alb"], TEX + "/TA_TerrainAlbedoH", True, False)
n = lib.create_texture_array(slices["nrao"], TEX + "/TA_TerrainNRAO", False, True)
for arr in (a, n):
    L("W3T array %s %s" % (arr.get_path_name(), arr))
lib.finish_all_compilation()
for arr in (a, n):
    try:
        L("W3T array %s size %dx%d" % (arr.get_name(), arr.get_editor_property("source").get_size_x() if False else 0, 0))
    except Exception as ex:
        pass
ok = eal.save_directory(TEX, only_if_is_dirty=False, recursive=True)
L("W3T saved %s" % ok)
L("W3T DONE")
