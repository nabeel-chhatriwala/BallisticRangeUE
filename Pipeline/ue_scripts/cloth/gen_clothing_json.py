# W9 MHCLOTH: writes Config/BRData/Human/clothing.json from built_mis.json.  python3 gen_clothing_json.py <out json> <enabled 0|1>
import json, sys, os
D = os.path.dirname(os.path.abspath(__file__))
mis = json.load(open(os.path.join(D, "built_mis.json")))
out, en = sys.argv[1], sys.argv[2] == "1"
old = json.load(open(out)) if os.path.exists(out) else {}
J = {
    "_doc": "W9 MHCLOTH: photoreal clothing switch + material overrides, applied by Human/BRHumanCloth.cpp in ABRHumanTarget::BuildFromVariant "
            "(before BLOOD / SLICE make their MIDs). enabled=false (or no file) = the shipped clothing exactly. variants.<v>.slots: material slot "
            "name -> MaterialInstance (children of /Game/BRHumanCloth/Materials/M_BRHC_Cloth). Per-human variation through Custom Primitive Data "
            "[cpdBase..+3] = seed, wear, dirt, lint (0..1; variation.* = defaults, *Jitter = +- random per actor; variants.<v>.wear/dirt/lint override). "
            "skin: the secondary body-skin override (hands / arms / neck), its own switch. Console: br.cloth.Force -1|0|1, br.cloth.SkinForce, br.cloth.Info. "
            "Sources / licences: ue_scripts/cloth/SOURCES.md; rebuild: ue_scripts/cloth/README.md.",
    "enabled": en,
    "cpdBase": 8,
    "variation": {"wear": 0.35, "wearJitter": 0.25, "dirt": 0.25, "dirtJitter": 0.2, "lint": 0.4, "lintJitter": 0.3},
    "variants": {},
    "skin": {"_doc": "secondary: visible body skin (hands / forearms): MI_BRHC_<v>_skin = today's skin MI + baked hand / wrist / elbow creases "
                     "(NormalTex) + skin micro-relief tile (DetailNormalTex / DetailMaskTex). Same masters as today (BLOOD / SLICE / GORE unchanged). "
                     "excludeSections: the head keeps its skin (face / neck = W9 MHGEN).",
             "enabled": (len(sys.argv) > 3 and sys.argv[3] == "1") or old.get("skin", {}).get("enabled", False),
             "excludeSections": ["head"], "variants": {}},
}
per = {"m03": {"wear": 0.6, "dirt": 0.5}, "f03h": {"dirt": 0.3}, "m04h": {"dirt": 0.3}, "f02": {"wear": 0.3}, "m01h": {"wear": 0.45}}
for v, slots in mis.items():
    e = {"slots": {s: p + "." + p.rsplit("/", 1)[1] for s, p in slots.items()}}
    e.update(per.get(v, {}))
    J["variants"][v] = e
sk = os.path.join(D, "built_skin_mis.json")
if os.path.exists(sk):
    for v, p in json.load(open(sk)).items():
        J["skin"]["variants"][v] = {"slots": {"skin": p + "." + p.rsplit("/", 1)[1]}}
skm = os.path.join(D, "built_skin_mh.json")
if os.path.exists(skm):
    for v, p in json.load(open(skm)).items():
        if v in J["skin"]["variants"]:
            J["skin"]["variants"][v]["slotsMH"] = {"skin": p + "." + p.rsplit("/", 1)[1]}
json.dump(J, open(out, "w"), indent=1)
print("wrote", out, "enabled", en, "variants", len(J["variants"]))
