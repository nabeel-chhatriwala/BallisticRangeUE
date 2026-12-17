# W14 KIT: enumerate every unique module key (+ its exact size / extras) that kit_layout can emit for the catalogue types
# over a realistic variant range (bays, storeys, roof overrides, shopfronts, arcade, depth). Output: records/spec.json for
# blender/kitgen.py.   python3 -P gen_spec.py [out.json]
import json, os, sys, itertools
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import kit_layout as K

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "records", "spec.json")
CHILDREN = {
    "glass_pane": [1.0, 0.012, 1.0], "glass_shop": [1.0, 0.012, 1.0], "shutter_leaf": [0.6, 0.04, 1.9],
    "door_leaf": [1.2, 0.06, 2.3], "roller_shutter": [4.0, 0.08, 3.8], "balcony_slab": [3.0, 1.05, 0.2],
    "balcony_rail": [3.0, 0.06, 1.02], "sign_plate": [2.2, 0.03, 0.5], "canopy_slab": [3.6, 1.65, 0.2],
}


def variants(t, d):
    big = t in ("townhall", "hotel", "station")
    bays = [d["bays"]] if big else sorted(set(b for b in range(max(1, d["bays"] - 2), d["bays"] + 4)))
    sto = [d["storeys"]] if big else sorted(set(s for s in (d["storeys"] - 1, d["storeys"], d["storeys"] + 1) if s >= 1))
    roofs = [d["roof"]]
    if d["family"] == "town" and not d.get("massing") and not d.get("shell"):
        roofs = ["gable", "hip", "flat"]
    if d["family"] == "modern":
        roofs = ["flat", "gable"]
    extra = [{}]
    if d["family"] == "town" and not d.get("shell") and not d.get("massing"):
        extra += [{"shopfronts": [0, 1, 2, 3, 4, 5]}, {"arcade": True}]
    if d["family"] == "modern":
        extra += [{"shopfronts": [0, 1, 2, 3]}]
    if d["family"] in ("civic", "precast") and not d.get("garage"):
        extra += [{"shopfronts": list(range(0, 8))}]
    if t in ("precast_2", "precast_3", "armoury"):
        extra += [{"depth": 10.0}, {"depth": 16.0}]
    for b, s, r, e in itertools.product(bays, sto, roofs, extra):
        spec = {"type": t, "bays": b, "storeys": s, "roof": r, "seed": 1}
        spec.update(e)
        yield spec


MAPS = os.path.dirname(HERE)
CONSUMERS = [  # read-only JSON written by the map agents (their exact specs -> exact modules, no nearest-size scaling)
    ("town", os.path.join(MAPS, "town", "data", "buildings.json")),
    ("lake", os.path.join(MAPS, "lake", "out", "structs.json")),
    ("academy", os.path.join(MAPS, "academy", "ue", "data", "report_campus.json")),
]


def consumer_specs():
    out = []
    for area, path in CONSUMERS:
        try:
            d = json.load(open(path))
        except Exception:
            continue
        n0 = len(out)
        if area == "lake":
            out += [k["spec"] for k in d.get("kit", []) if isinstance(k, dict) and "spec" in k]
        else:
            vals = d.get("buildings", d) if isinstance(d, dict) else d
            vals = vals.values() if isinstance(vals, dict) else vals
            for v in vals:
                if isinstance(v, dict) and isinstance(v.get("spec"), dict):
                    out.append(v["spec"])
        print("consumer specs %s: %d (%s)" % (area, len(out) - n0, path))
    return out


def all_specs():
    for t, d in K.TYPES.items():
        for spec in variants(t, d):
            yield t, spec
    for sp in consumer_specs():
        sp = {k: v for k, v in sp.items() if k not in ("origin", "yaw", "label")}
        if sp.get("type") in K.TYPES:
            yield sp["type"], sp


def main():
    mods = {}
    clash = 0
    for t, spec in all_specs():
        if True:
            _, pieces = K.layout(spec)
            for p in pieces:
                key = p["module"]
                e = mods.get(key)
                ent = {"size": [round(c, 4) for c in p["size"]], "role": p["role"]}
                for k in ("clip", "dormer", "kind", "pitch", "span"):
                    if k in p:
                        ent[k] = p[k]
                if e is None:
                    ent["count"] = 1
                    ent["types"] = [t]
                    mods[key] = ent
                else:
                    e["count"] += 1
                    if t not in e["types"]:
                        e["types"].append(t)
                    if max(abs(a - b) for a, b in zip(e["size"], ent["size"])) > 0.02 and not key.endswith(("/slab", "/mass",
                                                                                                         "roof_flat", "mansard_top", "/chimney",
                                                                                                         "terrace")):
                        clash += 1
                        if clash < 12:
                            print("size clash", key, e["size"], ent["size"])
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    tmp = OUT + ".tmp"
    json.dump({"modules": mods, "children": {k: {"size": v} for k, v in CHILDREN.items()}}, open(tmp, "w"), indent=1, sort_keys=True)
    os.replace(tmp, OUT)
    by = {}
    for k in mods:
        f = k.split("/")[0] + "/" + k.split("/")[1]
        by[f] = by.get(f, 0) + 1
    print("modules %d (size clashes %d) -> %s" % (len(mods), clash, OUT))
    for f in sorted(by):
        print("  %-28s %d" % (f, by[f]))


main()
