# W14 KIT (ue-py): (re)build the kit test level /Game/BRMaps/Kit/_Test/KitTest: ground, light, every building type and
# every prop through the public API (kit.place_building / kit.place_prop), then save. Re-runnable (clears its folders).
import sys, importlib
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/kit")
import unreal
import kitlib as K
import kit
importlib.reload(kit)

LEVEL = K.KIT + "/_Test/KitTest"
les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
if K.eal.does_asset_exist(LEVEL):
    les.load_level(LEVEL)
else:
    les.new_level(LEVEL)
sub = K.actor_sub()
# wipe everything this script placed before
n = 0
for a in sub.get_all_level_actors():
    if str(a.get_folder_path()).startswith("KitTest") or a.get_actor_label().startswith("KitTest_"):
        sub.destroy_actor(a); n += 1
unreal.log("KIT test level: cleared %d actors" % n)
V = unreal.Vector


def spawn(cls, label, loc, rot=unreal.Rotator(0, 0, 0)):
    a = sub.spawn_actor_from_class(cls, loc, rot)
    a.set_actor_label("KitTest_" + label)
    a.set_folder_path("KitTest/Env")
    return a


# ground 420 x 260 m, top at z 0
_gm = kit.manifest().get("materials", {})
_road = K.load(_gm["Ground/asphalt"]) if "Ground/asphalt" in _gm else K.load(K.KIT + "/Blockout/MI_KitBlock_Concrete")
g = K.spawn_mesh(K.load(kit.CUBE), V(15000, 9000, -50), unreal.Rotator(0, 0, 0), (420, 260, 1), "KitTest_Ground_asphalt",
                 "KitTest/Env", ["BRKit"], [_road])
sun = spawn(unreal.DirectionalLight, "Sun", V(0, 0, 2000), unreal.Rotator(0, -35, 125))
sc = sun.get_component_by_class(unreal.DirectionalLightComponent)
sc.set_editor_property("atmosphere_sun_light", True)
sc.set_editor_property("intensity", 9.0)
sc.set_mobility(unreal.ComponentMobility.MOVABLE)
spawn(unreal.SkyAtmosphere, "SkyAtmosphere", V(0, 0, 0))
sky = spawn(unreal.SkyLight, "SkyLight", V(0, 0, 500))
skc = sky.get_component_by_class(unreal.SkyLightComponent)
skc.set_editor_property("real_time_capture", True)
skc.set_mobility(unreal.ComponentMobility.MOVABLE)
fog = spawn(unreal.ExponentialHeightFog, "Fog", V(0, 0, 0))
fog.get_component_by_class(unreal.ExponentialHeightFogComponent).set_editor_property("fog_density", 0.008)
spawn(unreal.VolumetricCloud, "Clouds", V(0, 0, 0))
ppv = spawn(unreal.PostProcessVolume, "PPV", V(0, 0, 0))
ppv.set_editor_property("unbound", True)
ps = spawn(unreal.PlayerStart, "PlayerStart", V(2000, -2500, 120), unreal.Rotator(0, 0, 90))
ps.tags = [unreal.Name("Bench")]

# buildings: one of every type in rows along +x, fronts facing -y (yaw 0)
ROWS = [
    [("A", {}), ("B", {}), ("C", {"shopfronts": [0, 2]}), ("D", {}), ("E", {}), ("F", {}), ("massing", {}), ("shell", {})],
    [("townhall", {}), ("station", {}), ("hotel", {})],
    [("precast_2", {}), ("precast_3", {}), ("armoury", {}), ("garage", {}), ("gatehouse", {})],
]
cols = ["ochre", "oxide", "sage", "greyblue", "cream", "salmon", "white", "sand"]
y = 0.0
total = 0
LAYOUT_B = {}
for r, row in enumerate(ROWS):
    x = 0.0
    depth = 0.0
    for i, (t, extra) in enumerate(row):
        spec = {"type": t, "origin": [x, y, 0], "yaw": 0, "seed": 11 + i + 10 * r, "label": "KitTest_%s" % t,
                "weathering": i % 3}
        if K.KIT and t not in ("precast_2", "precast_3", "armoury", "garage", "gatehouse"):
            spec["colour"] = cols[i % len(cols)]
        spec.update(extra)
        acts = kit.place_building(spec, "KitTest/Buildings")
        total += len(acts)
        info = kit.building_info(spec)
        LAYOUT_B[t] = {"x0": x, "y0": y, "w": info["width"], "d": info["depth"]}
        x += info["width"] + 12.0
        depth = max(depth, info["depth"])
    # pavement strip (granite paving, 15 cm kerb) in front of the row
    pv = _gm.get("Ground/paving")
    if pv:
        K.spawn_mesh(K.load(kit.CUBE), V((x - 12.0) * 50.0, (y - 4.0) * 100.0, 7.5), unreal.Rotator(0, 0, 0), (x + 4.0, 8.0, 0.15),
                     "KitTest_Pavement%d_stone" % r, "KitTest/Env", ["BRKit"], [K.load(pv)])
    y += depth + 30.0 + (10.0 if r == 0 else 0.0)

# props: one of each along y = -20
x = 0.0
LAYOUT = {"props": {}, "buildings": LAYOUT_B}
for name, e in sorted(kit.manifest()["props"].items()):
    w = max(e["size"][0], 1.0)
    kit.place_prop(name, [x + w / 2.0, -20.0, 0.0], 0, "KitTest/Props", light=(name in kit.LAMP_LIGHTS))
    LAYOUT["props"][name] = {"x": round(x + w / 2.0, 3), "y": -20.0, "size": e["size"]}
    x += w + 2.0
import json as _json, os as _os
_p = "C:/Users/confido_employee/ue_scripts/maps/kit/records/kittest_layout.json"
_json.dump(LAYOUT, open(_p + ".tmp", "w"), indent=1, sort_keys=True)
_os.replace(_p + ".tmp", _p)
les.save_current_level()
unreal.log("KIT test level saved: %d building actors" % total)
