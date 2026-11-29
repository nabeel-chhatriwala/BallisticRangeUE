# W9 MHCLOTH (secondary): body-skin MIs for the visible hands / forearms. NEW assets only: /Game/BRHumanCloth/<v>/MI_BRHC_<v>_skin =
# a copy of today's skin MI (same parent master: BLOOD / SLICE / GORE treat it exactly as before) with
#   NormalTex      -> T_BRHC_<v>_SkinN (the variant's own skin normal map + baked knuckle / digital / palmar / wrist / elbow creases)
#   DetailNormalTex / DetailMaskTex -> T_BRHC_SkinMicro_N / _M (2K skin micro-relief tile: furrow lattice + pores)
# Applied by clothing.json "skin" (own switch, head section excluded: the face / neck are W9 MHGEN's).
import unreal, json, os
L = lambda s: unreal.log("MHCLOTH " + s)
W = lambda s: unreal.log_warning("MHCLOTH " + s)
MEL = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
SCR = r"C:\Users\confido_employee\ue_scripts\cloth"
SRC = r"C:\Users\confido_employee\ue_assets_cloth\skin"
ROOT = "/Game/BRHumanCloth"
VAR = r"C:\Users\confido_employee\ue_shadow_dest_mhcloth\BallisticRangeUE\Config\BRData\Human\variants.json"
IDS = ["m01h", "f01h", "f03h", "m04h", "m02", "f02", "m03"]
unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG false")


def imp(fname, kind):
    name = os.path.splitext(os.path.basename(fname))[0]
    task = unreal.AssetImportTask()
    task.filename = fname; task.destination_path = ROOT + "/Skin"; task.destination_name = name
    task.automated = True; task.replace_existing = True; task.save = False
    AT.import_asset_tasks([task])
    t = eal.load_asset(ROOT + "/Skin/" + name)
    if kind == "normal":
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP); t.set_editor_property("srgb", False)
        t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER_NORMAL_MAP)
    else:
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS); t.set_editor_property("srgb", False)
        t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER_SPECULAR)
    eal.save_loaded_asset(t, False)
    return t


micro_n = imp(os.path.join(SRC, "T_BRHC_SkinMicro_N.png"), "normal")
micro_m = imp(os.path.join(SRC, "T_BRHC_SkinMicro_M.png"), "mask")
V = json.load(open(VAR))["variants"]
out = {}
for v in IDS:
    mesh = unreal.load_asset(V[v]["body"])
    src = None
    for sm in mesh.get_editor_property("materials"):
        if str(sm.get_editor_property("material_slot_name")) == "skin":
            src = sm.get_editor_property("material_interface")
    if not isinstance(src, unreal.MaterialInstanceConstant):
        W("%s: no skin MI" % v); continue
    sn = imp(os.path.join(SRC, "T_BRHC_%s_SkinN.png" % v), "normal")
    path = "%s/%s/MI_BRHC_%s_skin" % (ROOT, v, v)
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    mi = eal.duplicate_asset(src.get_path_name().split(".")[0], path)     # a NEW asset: today's MI is only read
    names = [str(p.parameter_info.name) for p in src.get_editor_property("texture_parameter_values")]
    master_tex = [str(x) for x in MEL.get_texture_parameter_names(src.get_base_material())] if hasattr(MEL, "get_texture_parameter_names") else []
    MEL.set_material_instance_texture_parameter_value(mi, "NormalTex", sn)
    MEL.set_material_instance_scalar_parameter_value(mi, "NormalStrength", 1.0)
    MEL.set_material_instance_texture_parameter_value(mi, "DetailNormalTex", micro_n)
    if "DetailMaskTex" in master_tex or "DetailMaskTex" in names:
        MEL.set_material_instance_texture_parameter_value(mi, "DetailMaskTex", micro_m)
    MEL.update_material_instance(mi)
    eal.save_loaded_asset(mi, False)
    out[v] = path
    L("skin %s: %s <- %s (parent %s; master tex params %s)" % (v, path, src.get_name(), src.get_editor_property("parent").get_name(), master_tex))
json.dump(out, open(os.path.join(SCR, "built_skin_mis.json"), "w"), indent=1)
L("skin MIs %d" % len(out))
