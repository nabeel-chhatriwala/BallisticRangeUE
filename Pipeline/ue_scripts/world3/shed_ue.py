# WORLD3: 4K shed tiles (blender/world_hero/shed_tiles.py + adj_concrete.py) -> /Game/Range/Hero/ShedTex, swapped into the shed MIs
# (same world-box UVs / tile sizes). Old values -> props_backup.json.   run.sh cpu shed_ue.py
import json, os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/world3")
import importlib, w3lib
importlib.reload(w3lib)
from w3lib import *
B = "C:/Users/confido_employee/ue_assets_world/baked"
DEST = HERO + "/ShedTex"
BK = HERE + "/props_backup.json"
backup = json.load(open(BK)) if os.path.exists(BK) else {}
SETS = {"shed_concrete": ("W3_shed_concrete_albedo_g.jpg", ["/Game/Range/Content/MI/MI_BR_shed_shed_concrete"]),
        "shed_galv": ("W3_shed_galv_albedo.jpg", ["/Game/Range/Content/MI/MI_BR_shed_shed_galv"]),
        "shed_steel_paint": ("W3_shed_steel_paint_albedo.jpg", ["/Game/Range/Content/MI/MI_BR_shed_shed_steel_paint", "/Game/Range/Content/MI/MI_BR_role_shed_steel_paint_9"])}
for k, (alb, mis) in SETS.items():
    d = B + "/W3_" + k
    tb = eal.load_asset(DEST + "/T_W3_" + k + "_albedo") if False else None
    imp(d + "/" + alb, DEST, name="T_W3_" + k + "_albedo", save=False)
    imp(d + "/W3_" + k + "_orm.png", DEST, name="T_W3_" + k + "_orm", save=False)
    imp(d + "/W3_" + k + "_normal.png", DEST, name="T_W3_" + k + "_normal", save=False)
    ta = eal.load_asset(DEST + "/T_W3_" + k + "_albedo"); to = eal.load_asset(DEST + "/T_W3_" + k + "_orm"); tn = eal.load_asset(DEST + "/T_W3_" + k + "_normal")
    to.set_editor_property("srgb", False); to.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    tn.set_editor_property("srgb", False); tn.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
    tn.set_editor_property("flip_green_channel", True)
    for t in (ta, to, tn):
        eal.save_loaded_asset(t)
    for mp in mis:
        mi = eal.load_asset(mp)
        if mi is None:
            L("W3SHED WARN missing %s" % mp); continue
        cur = {str(p.parameter_info.name): p.parameter_value for p in mi.get_editor_property("texture_parameter_values")}
        on = cur.get("NormalTex")
        if on:
            L("W3SHED old normal %s flip=%s comp=%s" % (on.get_name(), on.get_editor_property("flip_green_channel"), on.get_editor_property("compression_settings")))
        for param, t in (("BaseColorTex", ta), ("ARMTex", to), ("NormalTex", tn)):
            backup.setdefault(mp, {}).setdefault(param, pathname(cur.get(param)))
            MEL.set_material_instance_texture_parameter_value(mi, param, t)
        MEL.set_material_instance_scalar_parameter_value(mi, "UseBaseTex", 1.0)
        MEL.set_material_instance_scalar_parameter_value(mi, "UseARM", 1.0)
        MEL.set_material_instance_scalar_parameter_value(mi, "NormalStrength", 1.0)
        MEL.update_material_instance(mi)
        eal.save_loaded_asset(mi)
        L("W3SHED %s <- %s" % (mi.get_name(), k))
json.dump(backup, open(BK, "w"), indent=1)
L("W3SHED DONE")
