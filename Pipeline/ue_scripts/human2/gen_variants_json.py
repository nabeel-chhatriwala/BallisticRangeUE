# HUMANASSET: writes Config/BRData/Human/variants.json (HUMANASSET owns this file) from ue_assets_human2/<id>/manifest.json
# for every variant whose assets were imported (ue_assets_human2/import_summary*.json or the /Game/BRHuman/<id> folder exists).
#   python3 gen_variants_json.py
import json, os, glob
SRC = "/mnt/c/Users/confido_employee/ue_assets_human2"
CONTENT = "/mnt/c/Users/confido_employee/BallisticRangeUE/Content/BRHuman2"
OUT = "/mnt/c/Users/confido_employee/BallisticRangeUE/Config/BRData/Human/variants.json"
IDLE = "/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle.MM_Idle"


def obj(path):
    return path + "." + path.rsplit("/", 1)[1]


variants = {}
OLD = json.load(open(OUT)) if os.path.exists(OUT) else {"variants": {}}
for mf in sorted(glob.glob(os.path.join(SRC, "*", "manifest.json"))):
    m = json.load(open(mf))
    vid = m["id"]
    if not os.path.exists(os.path.join(CONTENT, vid, "SKM_BRH_%s_torso.uasset" % vid)):
        continue
    D = "/Game/BRHuman2/" + vid
    phys = json.load(open(os.path.join(SRC, vid, "physics.json")))
    secs = [s for s in m["sections"] if s != "torso"]
    caps = {}
    for j, c in m.get("caps", {}).items():
        caps[j] = {"proximal": c["proximal"], "distal": c["distal"], "bone": c["bone"],
                   "stumpCap": obj(D + "/Caps/SKM_BRH_%s_cap_%s" % (vid, j)),
                   "severedLimb": obj(D + "/Sev/SKM_BRH_%s_%s_sev" % (vid, c["distal"])),
                   "capRadiusCm": c["radius_cm"], "capNormalUE": c["normal_ue"]}
    pm = {}
    for k, key in (("skin", "Skin"), ("cloth", "Cloth")):
        info = m["position_maps"].get(k)
        if info:
            pm[k] = {"texture": obj(D + "/Textures/T_BRH_%s_Pos%s" % (vid, key)), "res": info["res"], "boundsMinCm": info["boundsMinCm"],
                     "boundsMaxCm": info["boundsMaxCm"], "coverage": round(info["coverage"], 4)}
    variants[vid] = {
        "label": m["label"], "female": m["sex"] == "female", "ageYears": m["age_years"], "clothingSet": m["clothing_set"],
        "heightCm": m["height_cm"], "massKg": m["mass_kg"], "bmi": m["bmi"],
        "body": obj(D + "/SKM_BRH_%s_torso" % vid),
        "sections": [{"name": s, "mesh": obj(D + "/SKM_BRH_%s_%s" % (vid, s))} for s in secs],
        "physicsAsset": obj(D + "/PA_BRH_%s" % vid),
        "idleAnim": IDLE,
        "skeleton": "/Game/BRHuman/Skeleton/SK_BRHuman.SK_BRHuman",
        "materialSlots": {"skin": "skin (UV0 = skin mask atlas, shared by every section)",
                          "cloth": [s for s in m["materials"] if s.startswith("cloth")],
                          "other": [s for s in m["materials"] if not s.startswith("cloth") and s != "skin"]},
        "positionMaps": pm,
        "sever": caps,
        "bodyMassesKg": {b["bone"]: b["massKg"] for b in phys["bodies"]},
        "anatomy": {"mesh": obj(D + "/SKM_BRH_%s_anatomy" % vid), "primitives": "Human/Variants/%s.anatomy.json" % vid,
                    "note": "hidden skinned mesh (Leader Pose follower when wanted); primitives = ellipsoids / capsules in bone-local ref-pose cm"},
    }
doc0 = OLD
merged = dict(OLD.get("variants", {})); merged.update(variants)
doc = {"_doc": "HUMANASSET (owner). Entries m01..m04/f01..f03 = wave-4 set (/Game/BRHuman), m01h..f03h = wave-5 LOOK set (/Game/BRHuman2, same layout, subdivided bodies + hair cards). One entry per generated (fictional, adult) human. body = leader skeletal mesh (torso section, carries the physics asset); sections = Leader Pose followers (head + 12 limb sections, each with its skin and clothing pieces; head has eyes / teeth / tongue / brows / lashes / hair cards). All meshes share /Game/BRHuman/Skeleton/SK_BRHuman (UE5 mannequin bone names + hierarchy; SK_Mannequin is a compatible skeleton, so mannequin animations play). Masks: material params WoundMask / BloodMask (textures, UV0) + Wetness on every material; ONE skin UV0 atlas and ONE clothing UV0 atlas per character, shared by all sections. positionMaps: UV0 -> reference-pose component-space position (cm, float EXR imported RGBA16F, no mips, nearest). sever: per sever point the hidden stump cap (follower, show on sever) and the severed-limb mesh (distal section with weights folded onto its root bone + limb cap). See ~/.cache/ue_destruction/wave4/humanasset/ASSETS.md.",
       "variants": merged}
json.dump(doc, open(OUT, "w"), indent=1)
os.makedirs(os.path.join(os.path.dirname(OUT), "Variants"), exist_ok=True)
import shutil
for vid in variants:
    for src, dst in (("anatomy_primitives.json", "%s.anatomy.json" % vid), ("physics.json", "%s.physics.json" % vid)):
        f = os.path.join(SRC, vid, src)
        if os.path.exists(f):
            shutil.copyfile(f, os.path.join(os.path.dirname(OUT), "Variants", dst))
print("wrote", OUT, list(variants))
