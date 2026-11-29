# WORLD3: meshes with a translucent material slot cannot be Nanite (UE renders that slot with the default material) -> Nanite off.
import json, unreal
L = unreal.log; eal = unreal.EditorAssetLibrary
NAMES = ["binoculars_left", "binoculars_right", "flood_lights_standing_double_a_light_01", "flood_lights_standing_double_a_light_02",
         "flood_lights_wall_light", "hanging_industrial_lamp", "korean_fire_extinguisher_01", "portable_generator", "portable_welding_cart",
         "security_light_glass", "shed_slab_decals"]
done = []
for a in eal.list_assets("/Game/Imported/Range/Models", recursive=True, include_folder=False):
    n = a.split("/")[-1].split(".")[0]
    if n in NAMES and "/StaticMeshes/" in a:
        sm = eal.load_asset(a.split(".")[0])
        ns = sm.get_editor_property("nanite_settings")
        if ns.get_editor_property("enabled"):
            ns.set_editor_property("enabled", False); sm.set_editor_property("nanite_settings", ns)
            eal.save_loaded_asset(sm); done.append(n)
json.dump(done, open("C:/Users/confido_employee/ue_scripts/world3/nanite_off.json", "w"))
L("W3NT nanite off: %s" % done)
