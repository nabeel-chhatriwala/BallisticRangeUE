#!/usr/bin/env python3
# W14 KIT: writes kit_manifest.json from the layout table, the prop table and the import records (records/*.json, written
# by the UE build scripts). Pure python: python3 gen_manifest.py
import json, os, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import kit_layout as KL
import kit_props as KP


def rec(name):
    p = os.path.join(HERE, "records", name)
    return json.load(open(p)) if os.path.exists(p) else {}


def main():
    old = json.load(open(os.path.join(HERE, "kit_manifest.json"))) if os.path.exists(os.path.join(HERE, "kit_manifest.json")) else {}
    mrec = rec("modules.json")
    mods = mrec.get("modules", {}) if "modules" in mrec else mrec
    kids = mrec.get("children", {})
    props_rec = rec("props.json")
    mats = rec("materials.json")
    props = {}
    for k, v in KP.PROPS.items():
        e = dict(v)
        r = props_rec.get(k)
        if r:
            e.update(r)
        props[k] = e
    for k, r in props_rec.items():    # extra imported props not in the table
        if k not in props:
            props[k] = r
    m = {
        "version": int(old.get("version", 0)) + 1,
        "updated": time.strftime("%Y-%m-%d %H:%M"),
        "api": {
            "place_building": "kit.place_building(spec, folder) -> [actors]; spec keys: type, bays, storeys, origin [x,y,z] m "
                              "(front-left corner at ground), yaw deg, colour, weathering 0..2, roof gable|hip|mansard|flat|none, "
                              "arcade, shopfronts [bay idx], seed, label; additive optional keys: depth (m), corner left|right "
                              "(type D: which side has windows), door_bay (int|'mid'|null), shutters (bool, default seeded), "
                              "trim white|green|oxblood|grey (window joinery), signs (bool, shopfront sign plates)",
            "frame": "building-local x along the front facade from the origin, y into the depth, front faces -y; "
                     "world = origin + Rz(yaw)*local; yaw 90 -> facade along +Y facing +X",
            "place_prop": "kit.place_prop(name, xyz_m, yaw, folder, scale=1, light=False) -> actor; pivot bottom centre, length along x, "
                          "front -y; light=True adds the lamp's movable Point/SpotLight (lamp_post, lantern_wall, lamp_led, "
                          "floodlight_mast; tag BRKitLamp=<name>, attached to the prop)",
            "catalog": "kit.catalog() -> {buildings, props, materials, colours, modules, version}",
            "helpers": "kit.building_info(spec) -> footprint / height / anchors (world m) without spawning; kit.clear_folder(folder)",
        },
        "colours": dict(KL.COLOURS, **KL.PRECAST_COLOURS),
        "buildings": KL.catalog_buildings(),
        "props": props,
        "modules": mods,
        "children": kids,
        "materials": mats,
    }
    tmp = os.path.join(HERE, "kit_manifest.json.tmp")
    json.dump(m, open(tmp, "w"), indent=1)
    os.replace(tmp, os.path.join(HERE, "kit_manifest.json"))
    print("manifest v%d: %d building types, %d props (%d with meshes), %d modules, %d materials" % (
        m["version"], len(m["buildings"]), len(props), sum(1 for p in props.values() if p.get("mesh")), len(mods), len(mats)))


if __name__ == "__main__":
    main()
