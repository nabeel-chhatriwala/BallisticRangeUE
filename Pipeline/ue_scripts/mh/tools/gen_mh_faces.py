# W9 MHGEN: write Config/BRData/Human/mh_faces.json (real tree) from the built faces (out/inspect_<v>.json, skin_<v>.json,
# src/<v>/seam.json, mh_spec.json). enabled stays false (LEAD integrates). test=<v> makes _test a copy of that variant.
#   python gen_mh_faces.py [--test m01h] [--use-test-for-all 0|1] v1 v2 ...
import json, sys, os
D = "/mnt/c/Users/confido_employee/ue_scripts/mh"
REAL = "/mnt/c/Users/confido_employee/BallisticRangeUE/Config/BRData/Human/mh_faces.json"
args = sys.argv[1:]
test = None; utfa = True
if "--test" in args:
    i = args.index("--test"); test = args[i + 1]; del args[i:i + 2]
if "--use-test-for-all" in args:
    i = args.index("--use-test-for-all"); utfa = args[i + 1] == "1"; del args[i:i + 2]
spec = json.load(open(f"{D}/mh_spec.json"))
cur = json.load(open(REAL))
out = {"_doc": cur["_doc"], "enabled": False, "useTestForAll": utfa, "variants": {}}
SLOTS = {"skin": ["head_LOD1_shader_shader", "head_LOD3_shader_shader", "head_LOD57_shader_shader"],
         "eyes": ["eyeLeft_shader_shader", "eyeRight_shader_shader", "eyeshell_shader_shader", "eyeEdge_shader_shader", "cartilage_shader_shader"],
         "mouth": ["teeth_shader_shader", "saliva_shader_shader"], "hair": ["eyelashes_shader_shader", "eyelashes_HiLOD_shader_shader"]}
SLOTMAP = {"Hair": "hair", "Eyebrows": "eyebrows", "Eyelashes": "eyelashes", "Beard": "beard", "Mustache": "mustache", "Peachfuzz": "fuzz"}
for v in args:
    ins = json.load(open(f"{D}/out/inspect_{v}.json"))
    seam = json.load(open(f"{D}/src/{v}/seam.json"))
    sk = json.load(open(f"{D}/out/skin_{v}.json")) if os.path.exists(f"{D}/out/skin_{v}.json") else {}
    sp = spec["variants"][v]
    hair = []
    gs = {g["path"].split("/")[-1]: g for g in ins["grooms"]}
    for name, g in gs.items():
        if g["class"] != "GroomBindingAsset" or name.endswith("_Binding_2") or g["groom"].split("/")[-1].startswith("GroomAsset_"):
            continue
        groom = g["groom"].split(".")[0]
        gname = groom.split("/")[-1]
        slot = next((SLOTMAP[k] for k in SLOTMAP if gname.startswith(k) or gname.startswith(k + "s")), "hair")
        if gname.startswith("Beard") or gname.startswith("Goatee"):
            slot = "beard"
        cards = "/".join(groom.split("/")[:-1]) + "/%s_CardsMesh_Group0_LOD0" % gname
        e = {"slot": slot, "groom": groom, "binding": g["path"]}
        # no separate "cards" mesh: the cards LODs render correctly only through the groom component (it binds the cards
        # atlas textures); a raw cards static mesh drew untextured red planes (LEAD review 08:00). cardsLod -1 = groom auto LOD
        e["cardsLod"] = -1
        hair.append(e)
    br = sk.get("br_lin") or seam["neck_albedo"]["linear"]
    mh = sk.get("mh_lin")
    tint = [round(mh[i] / br[i], 4) for i in range(3)] if mh else [1.0, 1.0, 1.0]
    tint_method = "albedo ratio (synthesized MH neck band / BR texture)"
    if os.path.exists(f"{D}/out/seam_tint.json"):
        stj = json.load(open(f"{D}/out/seam_tint.json")).get(v)
        if stj:
            tint = stj["bodyTintLinear"]; tint_method = stj["method"]
    out["variants"][v] = {
        "face": ins["face"],
        "faceAnimBP": "",
        "postProcessAnimBP": "/Game/BRHumanMH/Common/Face/ABP_Face_PostProcess",
        "hair": sorted(hair, key=lambda e: e["slot"]),
        "materialSlots": SLOTS,
        "skinToneLinear": [round(x, 4) for x in (mh or br)],
        "irisColor": sp["eyes"], "ageYears": sp["age"], "sex": sp["sex"],
        "alignBone": "head", "refFrame": "br_body",
        "bodyTintLinear": tint,
        "lods": len(ins["verts"]), "lodVerts": ins["verts"],
        "skin": {"mhSkinUV": [sk.get("u"), sk.get("v")], "neckDeltaE76": round(sk.get("dE76", -1), 2), "brNeckLinear": [round(x, 4) for x in br],
                 "bodySkinTint": tint,
                 "bodyTintMethod": tint_method, "_bodySkinTint": "multiply the BR body skin MIs' 'Tint' (linear) by this while the MetaHuman face is active so the body matches the face albedo at the seam (BR skin MIs use Tint=1)"},
        "neck": {"seamBone": "neck_02", "ringCenter": [round(x, 3) for x in seam["center"]], "ringNormal": [round(x, 4) for x in seam["normal"]],
                 "method": "MetaHuman bust plane-cut at the robust plane of the BR head's neck-cap ring (neck_02, BR component frame); the new boundary "
                           "is moved onto the BR ring (height h(theta) + radius r(theta) from the 86-vertex loop) with a 2 cm smooth falloff above, "
                           "normals/tangents rebuilt; the face's chain joints sit at the BR reference positions (SetBodyJoints) so the boundary "
                           "follows neck_01/neck_02 like the BR torso's open neck edge (ue_scripts/mh/seam_trim.py)"},
        "notes": "fictional: MetaHuman parametric face fitted to our MakeHuman head %s (NRICP + FitStateToTargetVertices), cloud auto-rig JointsAndBlendShapes, "
                 "4K face texture sources, Optimized/High assembly (4 LODs, LOD0 = %d verts, blend shapes not kept by Optimized), grooms: %s"
                 % (v, ins["verts"][0], ", ".join(sorted(e["groom"].split("/")[-1] for e in hair)))}
if test:
    t = dict(out["variants"][test]); t["notes"] = "_test = copy of %s (generated face). " % test + t["notes"]
    out["variants"]["_test"] = t
json.dump(out, open(REAL, "w"), indent=1)
print("wrote", REAL, list(out["variants"].keys()))
