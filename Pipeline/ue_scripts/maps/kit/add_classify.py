# W14 KIT: add the kit material classes to Config/BRData/Materials/classify.json (tagged "_w14": "KIT"; files are merged per id,
# so these entries carry their full physical definition; frag / fx / penetration fall back to the archetype defaults).
# Idempotent; writes a temp file then moves it into place.   python3 -I add_classify.py
import json, os
P = "/mnt/c/Users/confido_employee/BallisticRangeUE/Config/BRData/Materials/classify.json"
NEW = {
    "plaster": {"_w14": "KIT", "archetype": "Concrete", "density": 1750, "strength": 0.55, "thicknessCm": 50,
                "interiorColor": [0.40, 0.34, 0.27], "look": {"color": [0.55, 0.50, 0.42], "roughness": 0.9},
                "classifyPriority": 73, "keywords": ["plaster", "stucco"]},
    "sandstone": {"_w14": "KIT", "archetype": "Stone", "density": 2300, "strength": 0.7,
                  "interiorColor": [0.50, 0.42, 0.30], "look": {"color": [0.55, 0.48, 0.36], "roughness": 0.85},
                  "classifyPriority": 56, "keywords": ["stone_trim", "stone_rustic", "sandstone"]},
    "slate": {"_w14": "KIT", "archetype": "Stone", "density": 2750, "strength": 0.9, "thicknessCm": 1.2,
              "interiorColor": [0.05, 0.055, 0.06], "look": {"color": [0.08, 0.09, 0.1], "roughness": 0.7},
              "classifyPriority": 74, "keywords": ["slate"]},
    "clay_tile": {"_w14": "KIT", "archetype": "Ceramic", "density": 1900, "strength": 0.7, "thicknessCm": 1.5,
                  "interiorColor": [0.36, 0.11, 0.045], "look": {"color": [0.3, 0.09, 0.04], "roughness": 0.75},
                  "classifyPriority": 76, "keywords": ["rooftile", "clay_tile"]},
    "copper_sheet": {"_w14": "KIT", "archetype": "SheetMetal", "density": 8900, "strength": 0.6, "thicknessCm": 0.07,
                     "interiorColor": [0.62, 0.27, 0.12], "look": {"color": [0.2, 0.35, 0.28], "roughness": 0.55},
                     "classifyPriority": 53, "keywords": ["copper_patina", "kit_copper"]},
    "car_body": {"_w14": "KIT", "archetype": "SheetMetal", "density": 7850, "strength": 0.8, "thicknessCm": 0.08,
                 "interiorColor": [0.3, 0.3, 0.31], "look": {"color": [0.2, 0.2, 0.2], "roughness": 0.3},
                 "classifyPriority": 54, "keywords": ["carbody", "car_body"]},
    "asphalt": {"_w14": "KIT", "archetype": "Concrete", "density": 2350, "strength": 0.45,
                "interiorColor": [0.035, 0.034, 0.032], "look": {"color": [0.05, 0.05, 0.05], "roughness": 0.85},
                "classifyPriority": 69, "keywords": ["asphalt"]},
}
# object-name overrides (first match wins; only used when the struck face's material did not classify, i.e. blasts /
# faceless queries on multi-slot meshes). Without them a blast classified kit wall modules by their mesh name
# ("..._window_..." -> glass, priority 100) and shattered whole walls as glass; props fell to "sheet metal (default)".
OVERRIDES = [
    ("_roof_hvac", "sheet_steel"), ("_roof_hatch", "sheet_steel"), ("_roof_vent", "sheet_steel"),
    ("sm_kit_roof_slope_concrete", "concrete"), ("sm_kit_roof_mansard_top", "concrete"),
    ("sm_kit_roof_slope_tile", "clay_tile"), ("sm_kit_roof_hipl_tile", "clay_tile"), ("sm_kit_roof_hipr_tile", "clay_tile"),
    ("sm_kit_roof_hipend_tile", "clay_tile"), ("sm_kit_roof_dormer_tile", "clay_tile"),
    ("sm_kit_roof_", "slate"),
    ("sm_kit_precast_", "concrete"),
    ("sm_kit_town_", "plaster"), ("sm_kit_civic_", "plaster"), ("sm_kit_modern_", "plaster"),
    ("sm_prop_car_", "car_body"), ("sm_prop_coach", "car_body"), ("sm_prop_van", "car_body"), ("sm_prop_sat_truck", "car_body"),
    ("sm_prop_bench", "hardwood"), ("sm_prop_market_stall", "pine"), ("sm_prop_cafe_set", "aluminium"),
    ("sm_prop_event_tent", "aluminium"), ("sm_prop_press_riser", "aluminium"), ("sm_prop_stage", "aluminium"),
    ("sm_prop_drinking_fountain", "stone"), ("sm_prop_memorial", "stone"), ("sm_prop_planter", "stone"),
    ("sm_prop_pa_tower", "pine"), ("sm_prop_bus_shelter", "sheet_steel"),
]
txt = open(P).read()
lines = txt.split("\n")
# drop earlier KIT lines (idempotent), then append compact one-line entries after the last material entry
lines = [l for l in lines if '"_w14": "KIT"' not in l]
oi = next(i for i, l in enumerate(lines) if l.strip().startswith('"overrides"'))
oc = next(i for i in range(oi + 1, len(lines)) if lines[i].strip().startswith("]"))
if not lines[oc - 1].rstrip().endswith(","):
    lines[oc - 1] = lines[oc - 1].rstrip() + ","
ov = ['    {"match": %s, "material": %s, "_w14": "KIT"}%s' % (json.dumps(m), json.dumps(c), "," if j < len(OVERRIDES) - 1 else "")
      for j, (m, c) in enumerate(OVERRIDES)]
lines[oc:oc] = ov
mi = next(i for i, l in enumerate(lines) if l.strip().startswith('"materials"'))
close = next(i for i in range(mi + 1, len(lines)) if lines[i].rstrip() == "  }")
last = close - 1
if not lines[last].rstrip().endswith(","):
    lines[last] = lines[last].rstrip() + ","
new = []
items = list(NEW.items())
for j, (k, v) in enumerate(items):
    new.append("    %-15s %s%s" % (json.dumps(k) + ":", json.dumps(v), "," if j < len(items) - 1 else ""))
lines[close:close] = new
out = "\n".join(lines)
d = json.loads(out)
assert all(k in d["materials"] for k in NEW)
assert all(c in d["materials"] for _, c in OVERRIDES), [c for _, c in OVERRIDES if c not in d["materials"]]
assert sum(1 for o in d["overrides"] if o.get("_w14") == "KIT") == len(OVERRIDES)
tmp = P + ".kit.tmp"
with open(tmp, "w") as f:
    f.write(out)
json.load(open(tmp))
os.replace(tmp, P)
print("classify.json: %d KIT classes, %d KIT overrides, %d materials total" % (len(NEW), len(OVERRIDES), len(d["materials"])))
