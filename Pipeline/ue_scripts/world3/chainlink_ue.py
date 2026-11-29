# WORLD3: 2K chain-link wire (Poly Haven modular_chainlink_fence wire, rotated like range/gen_textures.py) -> MI_BR_ChainlinkWire
import json, os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/world3")
import importlib, w3lib
importlib.reload(w3lib)
from w3lib import *
S = "C:/Users/confido_employee/ue_assets_world/tex"
BK = HERE + "/props_backup.json"
backup = json.load(open(BK)) if os.path.exists(BK) else {}
D = HERO + "/PropTex/chainlink"
imp(S + "/T_W3_ChainlinkWire_D.png", D, name="T_W3_ChainlinkWire_D", save=False)
imp(S + "/T_W3_ChainlinkWire_ARM.png", D, name="T_W3_ChainlinkWire_ARM", save=False)
td = eal.load_asset(D + "/T_W3_ChainlinkWire_D"); ta = eal.load_asset(D + "/T_W3_ChainlinkWire_ARM")
td.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_SHARPEN4)
ta.set_editor_property("srgb", False); ta.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
eal.save_loaded_asset(td); eal.save_loaded_asset(ta)
mp = "/Game/Range/Content/MI/MI_BR_ChainlinkWire"
mi = eal.load_asset(mp)
cur = {str(p.parameter_info.name): p.parameter_value for p in mi.get_editor_property("texture_parameter_values")}
for k, t in (("BaseColorTex", td), ("ARMTex", ta)):
    backup.setdefault(mp, {}).setdefault(k, pathname(cur.get(k)))
    MEL.set_material_instance_texture_parameter_value(mi, k, t)
MEL.update_material_instance(mi); eal.save_loaded_asset(mi)
json.dump(backup, open(BK, "w"), indent=1)
L("W3CL DONE")
