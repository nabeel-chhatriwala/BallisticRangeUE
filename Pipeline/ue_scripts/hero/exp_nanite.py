# experiment: toggle Nanite on hero meshes listed in HERO_EXP (name:0|1,...) and save
import os, unreal
eal = unreal.EditorAssetLibrary
for spec in os.environ.get("HERO_EXP", "").split(","):
    if not spec: continue
    n, v = spec.split(":")
    p = "/Game/BRWeapons/Hero/" + n
    m = eal.load_asset(p)
    ns = m.get_editor_property("nanite_settings"); ns.enabled = (v == "1")
    m.set_editor_property("nanite_settings", ns)
    eal.save_loaded_asset(m)
    unreal.log("HEROEXP %s nanite=%s" % (p, v))
