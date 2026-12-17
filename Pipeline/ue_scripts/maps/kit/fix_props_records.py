# W14 KIT one-off: fix records/props.json yaw offsets / sizes written before the axis fix (2026-12-11). python3 -I fix_props_records.py
import json, os
P = os.path.join(os.path.dirname(os.path.abspath(__file__)), "records", "props.json")
r = json.load(open(P))
for k, e in r.items():
    mn, mx = e["ue_bbox"]
    e["size"] = [round(mx[i] - mn[i], 3) for i in range(3)]
    e["yaw_offset"] = 0.0 if "/Vehicles/" in e["mesh"] else 180.0
json.dump(r, open(P + ".tmp", "w"), indent=1, sort_keys=True)
os.replace(P + ".tmp", P)
print("fixed", len(r), {k: (e["size"], e["yaw_offset"]) for k, e in list(r.items())[:4]})
