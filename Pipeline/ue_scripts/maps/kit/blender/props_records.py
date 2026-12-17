# W14 KIT props: normalise the per-prop record fragments (gen/props/rec/*.json) and rebuild records/props_src.json.
#   python3 -I props_records.py
# source -> exactly "procedural" | "bk:<id>" | "ph:<id>"; the builder script goes to "script"; procedural props that embed
# CC0 texture sets get "textures" with the image names found in the GLB (provenance: LICENSES.md rows).
import glob, json, os, struct

GEN = "/mnt/c/Users/confido_employee/ue_assets_w14/kit/gen/props"
REC = os.path.join(GEN, "rec")
SRC_JSON = "/mnt/c/Users/confido_employee/ue_scripts/maps/kit/records/props_src.json"
SCRIPT = {"street": "props_street.py", "event": "props_event.py"}


def glb_images(path):
    b = open(path, "rb").read()
    n = struct.unpack("<I", b[12:16])[0]
    j = json.loads(b[20:20 + n])
    return [i.get("name", "") for i in j.get("images", [])]


allr = {}
for f in sorted(glob.glob(os.path.join(REC, "*.json"))):
    d = json.load(open(f))
    for k, r in d.items():
        src, auth = r.get("source", ""), r.get("author", "") or ""
        for s in (src, auth):
            if "props_street" in s:
                r["script"] = "props_street_veh.py" if k in ("coach", "sat_truck") else "props_street.py"
            if "props_event" in s:
                r["script"] = "props_event.py"
        if src.startswith("procedural") and not src.startswith("procedural +"):
            r["source"] = "procedural"
        if r["source"] == "procedural" and auth.startswith("procedural"):
            r["author"] = ""
        r.setdefault("script", {"car_sedan": "props_veh_cars.py", "car_estate": "props_veh_cars.py",
                                "car_suv": "props_veh_cars.py", "van": "props_veh_van.py",
                                "van_police": "props_veh_van.py", "van_isd": "props_veh_van.py"}.get(k, r.get("script", "")))
        if k in ("coach", "sat_truck"):
            r["script"] = "props_street_veh.py"
        if os.path.exists(r["glb"]):
            imgs = [i for i in glb_images(r["glb"]) if not i.endswith(("_pal", "_orm"))]
            if imgs and r["source"] == "procedural":
                r["textures"] = "CC0 texture sets (Poly Haven / ambientCG via fetch.py, see LICENSES.md) or generated: " + ", ".join(sorted(set(imgs)))[:400]
            r["glb_mb"] = round(os.path.getsize(r["glb"]) / 1e6, 2)
        allr[k] = r
        tmp = f + ".tmp"
        json.dump({k: r}, open(tmp, "w"), indent=1)
        os.replace(tmp, f)
tmp = SRC_JSON + ".tmp"
json.dump(dict(sorted(allr.items())), open(tmp, "w"), indent=1)
os.replace(tmp, SRC_JSON)
print("records", len(allr))
