# W9 MHGEN: post-build step per variant (in MHGen): neck-seam trim of the assembled face (in place, once: metadata tag
# BRMH_SeamTrim), drop unreferenced build leftovers (GroomAsset_N / StaticMesh_N duplicates) and the MetaHuman body
# (the BR body is used), dump the trimmed LOD0 for renders.  args: out/args_post.json {"variants": [...], "force": false}
import sys, json, os
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib, mhcore, seam_trim
from mhlib import note, step, guard

A = json.load(open(os.path.join(mhcore.OUT, "args_post.json")))
EAL = unreal.EditorAssetLibrary
ar = unreal.AssetRegistryHelpers.get_asset_registry()
for V in A["variants"]:
    mhlib.set_result_file("post_%s.txt" % V)
    root = "/Game/BRHumanMH/%s/MH_%s" % (V, V)
    fp = "%s/Face/SKM_MHC_%s_FaceMesh" % (root, V)
    skm = unreal.load_asset(fp)
    if skm is None:
        note("no face " + fp); continue
    step("trim")
    tag = EAL.get_metadata_tag(skm, "BRMH_SeamTrim")
    if tag and not A.get("force"):
        note("already trimmed", tag=tag)
    else:
        seam = json.load(open(os.path.join(mhcore.MH, "src", V, "seam.json")))
        rep = seam_trim.trim(skm, seam)
        note("trim report", **rep)
        EAL.set_metadata_tag(skm, "BRMH_SeamTrim", "plane+ring snap, falloff 2 cm, %s" % json.dumps(rep["verts_after"]))
        EAL.save_loaded_asset(skm, False)
    r = guard(mhlib.sub().get_mesh_data_for_conforming, skm)
    if r:
        mhlib.dump_json("face_%s_final.json" % V, {"verts": mhlib.vec_list(r[0]), "tris": list(r[1])})
    step("haircolour")
    # the assembled actor BP applies the groom instance parameters (Melanin, Redness, Whiteness) at runtime; the game spawns
    # only the groom components, so bake the colour into the groom material instances (M_hair_v4 / M_Facial_Hair params)
    spec = json.load(open(os.path.join(mhcore.MH, "mh_spec.json")))["variants"][V]["hair"]
    t = spec.get("tint_srgb", [0.1, 0.08, 0.06]); grey = spec.get("grey", 0.0)
    lum = 0.2126 * t[0] + 0.7152 * t[1] + 0.0722 * t[2]
    mel = max(0.08, min(1.0, 1.05 - 2.6 * lum)); red = max(0.0, min(1.0, (t[0] - t[2]) / max(0.05, t[0]) * 0.55))
    if grey > 0:
        mel = 0.55; red = 0.1
    if spec.get("melanin") is not None:
        mel = spec["melanin"]
    MEL = unreal.MaterialEditingLibrary
    done = []
    for p in EAL.list_assets(root + "/Grooms", recursive=False):
        a = unreal.load_asset(p.split(".")[0])
        if a is None or a.get_class().get_name() != "MaterialInstanceConstant":
            continue
        nm = p.split("/")[-1].split(".")[0]
        m_ = mel if "Eyelash" not in nm else min(1.0, mel + 0.1)
        for k, val in (("hairMelanin", m_), ("hairRedness", red), ("WhiteAmount", grey)):
            MEL.set_material_instance_scalar_parameter_value(a, k, val)
        MEL.update_material_instance(a)
        EAL.save_loaded_asset(a, False)
        done.append(nm)
    note("hair colour baked", melanin=round(mel, 3), redness=round(red, 3), white=grey, mis=done)
    step("groomfix")
    import groom_fix
    guard(groom_fix.fix_variant, V)
    step("cleanup")
    removed = []
    for p in EAL.list_assets(root + "/Grooms", recursive=False):
        nm = p.split("/")[-1].split(".")[0]
        if nm.startswith("GroomAsset_") or nm.startswith("StaticMesh_"):
            pk = p.split(".")[0]
            refs = ar.get_referencers(pk, unreal.AssetRegistryDependencyOptions()) or []
            if not refs:
                if EAL.delete_asset(pk):
                    removed.append(nm)
    if A.get("drop_body", True) and EAL.does_directory_exist(root + "/Body"):
        # the BP references the MetaHuman body; the game uses only the face (+ grooms); keep the BP out of the copy instead
        pass
    note("cleanup", removed=removed)
    step(None)
note("DONE")
