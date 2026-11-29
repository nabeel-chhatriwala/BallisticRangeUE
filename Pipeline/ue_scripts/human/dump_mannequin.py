# HUMANASSET: read-only dump of the UE5 template mannequin (SK_Mannequin ref pose, PA_Mannequin bodies/constraints) and an
# FBX export of SKM_Manny_Simple / SKM_Quinn_Simple, used as the skeleton template for the generated humans.
# Writes only files under C:\Users\confido_employee\ue_assets_human\ref\ (no asset is saved).
import unreal, json, os
OUT = r"C:\Users\confido_employee\ue_assets_human\ref"
os.makedirs(OUT, exist_ok=True)
L = unreal.log
eal = unreal.EditorAssetLibrary
sk = eal.load_asset("/Game/Characters/Mannequins/Meshes/SK_Mannequin")
res = {"bones": []}
try:
    pose = unreal.AnimPoseExtensions.get_reference_pose(sk)
    names = unreal.AnimPoseExtensions.get_bone_names(pose)
    for n in names:
        w = unreal.AnimPoseExtensions.get_bone_pose(pose, n, unreal.AnimPoseSpaces.WORLD)
        l = unreal.AnimPoseExtensions.get_bone_pose(pose, n, unreal.AnimPoseSpaces.LOCAL)
        par = ""
        try:
            par = str(unreal.AnimPoseExtensions.get_parent_bone_name(pose, n)) if hasattr(unreal.AnimPoseExtensions, "get_parent_bone_name") else ""
        except Exception as e:
            par = "?"
        def tj(t):
            q = t.rotation
            return {"t": [t.translation.x, t.translation.y, t.translation.z], "q": [q.x, q.y, q.z, q.w], "s": [t.scale3d.x, t.scale3d.y, t.scale3d.z]}
        res["bones"].append({"name": str(n), "parent": par, "world": tj(w), "local": tj(l)})
except Exception as e:
    L("HUMANASSET dump pose failed: %s" % e)
# parents through the skeletal mesh (SkeletalMesh python has no ref skeleton access in every version; try a few)
for mp in ["/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple", "/Game/Characters/Mannequins/Meshes/SKM_Quinn_Simple"]:
    m = eal.load_asset(mp)
    nm = mp.split("/")[-1]
    try:
        ss = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
    except Exception:
        ss = None
    try:
        res.setdefault("mesh_info", {})[nm] = {"lods": m.get_lod_num() if hasattr(m, "get_lod_num") else -1,
            "materials": [str(sm.material_slot_name) for sm in m.materials]}
    except Exception as e:
        L("HUMANASSET mesh info failed %s" % e)
# physics asset
pa = eal.load_asset("/Game/Characters/Mannequins/Rigs/PA_Mannequin")
pres = {"bodies": [], "constraints": []}
try:
    for b in pa.get_editor_property("skeletal_body_setups"):
        ag = b.get_editor_property("agg_geom")
        d = {"bone": str(b.get_editor_property("bone_name")), "sphyl": [], "box": [], "sphere": [], "convex": len(ag.get_editor_property("convex_elems"))}
        for s in ag.get_editor_property("sphyl_elems"):
            c = s.get_editor_property("center"); r = s.get_editor_property("rotation")
            d["sphyl"].append({"c": [c.x, c.y, c.z], "r": [r.pitch, r.yaw, r.roll], "radius": s.get_editor_property("radius"), "length": s.get_editor_property("length")})
        for s in ag.get_editor_property("box_elems"):
            c = s.get_editor_property("center"); r = s.get_editor_property("rotation")
            d["box"].append({"c": [c.x, c.y, c.z], "r": [r.pitch, r.yaw, r.roll], "x": s.x, "y": s.y, "z": s.z})
        for s in ag.get_editor_property("sphere_elems"):
            c = s.get_editor_property("center")
            d["sphere"].append({"c": [c.x, c.y, c.z], "radius": s.get_editor_property("radius")})
        try:
            bi = b.get_editor_property("default_instance")
            d["mass_scale"] = bi.get_editor_property("mass_scale")
            for k in ["override_mass", "mass_in_kg_override", "linear_damping", "angular_damping"]:
                try: d[k] = bi.get_editor_property(k)
                except Exception as e: d[k] = "n/a"
        except Exception as e:
            d["bi_err"] = str(e)
        try: d["physics_type"] = str(b.get_editor_property("physics_type"))
        except Exception: pass
        pres["bodies"].append(d)
except Exception as e:
    L("HUMANASSET PA bodies failed %s" % e)
try:
    for c in pa.get_editor_property("constraint_setup"):
        ci = c.get_editor_property("default_instance")
        d = {"b1": str(ci.get_editor_property("constraint_bone1")), "b2": str(ci.get_editor_property("constraint_bone2"))}
        try:
            pi = ci.get_editor_property("profile_instance")
            cone = pi.get_editor_property("cone_limit"); tw = pi.get_editor_property("twist_limit")
            d["swing1"] = [str(cone.get_editor_property("swing1_motion")), cone.get_editor_property("swing1_limit_degrees")]
            d["swing2"] = [str(cone.get_editor_property("swing2_motion")), cone.get_editor_property("swing2_limit_degrees")]
            d["twist"] = [str(tw.get_editor_property("twist_motion")), tw.get_editor_property("twist_limit_degrees")]
        except Exception as e:
            d["err"] = str(e)
        for k in ["pos1", "pri_axis1", "sec_axis1", "pos2", "pri_axis2", "sec_axis2"]:
            try:
                v = ci.get_editor_property(k); d[k] = [v.x, v.y, v.z]
            except Exception as e:
                d[k] = "n/a"
        pres["constraints"].append(d)
except Exception as e:
    L("HUMANASSET PA constraints failed %s" % e)
res["pa"] = pres
# skeleton retarget modes
try:
    res["skeleton_props"] = {"compatible": [str(x) for x in sk.get_editor_property("compatible_skeletons")]}
except Exception as e:
    res["skeleton_props"] = str(e)
with open(os.path.join(OUT, "mannequin_ref.json"), "w") as f:
    json.dump(res, f, indent=1)
L("HUMANASSET dump done: %d bones, %d bodies, %d constraints" % (len(res["bones"]), len(pres["bodies"]), len(pres["constraints"])))
