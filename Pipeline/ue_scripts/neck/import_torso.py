# W9 NECK: re-import SKM_BRH_<v>_torso from the rebuilt FBX (only the neck skin moved; same topology / weights / UVs /
# bones), keeping the asset's material slots, LOD settings, physics asset and every other property.
# args: ue_scripts/neck/out/args_import.json  {"variants": {"m02": {"fbx": "C:/...", "orig": "/Game/...", "dest": "/Game/..."}}}
#   dest == orig -> publish in place;  dest != orig -> duplicate orig to dest first (shadow test copy)
import unreal, json, os
D = r"C:\Users\confido_employee\ue_scripts\neck\out"
A = json.load(open(os.path.join(D, "args_import.json")))
eal = unreal.EditorAssetLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
ss = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
SKIP = {"asset_import_data", "thumbnail_info", "sampling_info"}


def props(m):
    out = {}
    for n in sorted(dir(m)):
        if n.startswith("_") or n in SKIP:
            continue
        try:
            v = m.get_editor_property(n)
        except Exception:
            continue
        if n == "materials":
            v = [(str(x.get_editor_property("material_slot_name")), x.get_editor_property("material_interface").get_path_name() if x.get_editor_property("material_interface") else None,
                  str(x.get_editor_property("imported_material_slot_name"))) for x in v]
        elif isinstance(v, unreal.Object):
            v = v.get_path_name()
        out[n] = str(v)[:400]
    out["_lods"] = ss.get_lod_count(m)
    out["_verts"] = [ss.get_num_verts(m, i) for i in range(ss.get_lod_count(m))]
    try:
        out["_sockets"] = [str(m.get_socket_by_index(i).get_editor_property("socket_name")) for i in range(m.num_sockets())]
    except Exception as e:
        out["_sockets"] = "err %s" % e
    return out


def import_over(fbx, dest_dir, name, skeleton):
    t = unreal.AssetImportTask()
    t.filename = fbx; t.destination_path = dest_dir; t.destination_name = name
    t.automated = True; t.replace_existing = True; t.save = False
    o = unreal.FbxImportUI()
    o.import_mesh = True; o.import_as_skeletal = True; o.import_animations = False; o.import_materials = False; o.import_textures = False
    o.create_physics_asset = False
    o.mesh_type_to_import = unreal.FBXImportType.FBXIT_SKELETAL_MESH
    o.skeleton = skeleton
    sm = o.skeletal_mesh_import_data
    sm.set_editor_property("import_morph_targets", False)
    sm.set_editor_property("update_skeleton_reference_pose", False)
    sm.set_editor_property("use_t0_as_ref_pose", False)
    sm.set_editor_property("convert_scene", True)
    sm.set_editor_property("force_front_x_axis", False)
    sm.set_editor_property("convert_scene_unit", False)
    sm.set_editor_property("import_meshes_in_bone_hierarchy", True)
    sm.set_editor_property("normal_import_method", unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
    sm.set_editor_property("normal_generation_method", unreal.FBXNormalGenerationMethod.MIKK_T_SPACE)
    sm.set_editor_property("preserve_smoothing_groups", True)
    t.options = o
    AT.import_asset_tasks([t])
    return eal.load_asset(dest_dir + "/" + name)


report = {}
for vid, a in A["variants"].items():
    orig, dest, fbx = a["orig"], a["dest"], a["fbx"]
    om = eal.load_asset(orig)
    before = props(om)
    keep = {k: om.get_editor_property(k) for k in ("lod_settings", "physics_asset", "shadow_physics_asset", "post_process_anim_blueprint",
                                                   "positive_bounds_extension", "negative_bounds_extension", "enable_per_poly_collision")
            if k in before}
    mats = {str(x.get_editor_property("material_slot_name")): x.get_editor_property("material_interface") for x in om.get_editor_property("materials")}
    skel = om.get_editor_property("skeleton")
    nl = ss.get_lod_count(om)
    if dest != orig:
        if eal.does_asset_exist(dest):
            eal.delete_asset(dest)
        eal.duplicate_asset(orig, dest)
    ddir, dname = dest.rsplit("/", 1)
    m = import_over(fbx, ddir, dname, skel)
    if not isinstance(m, unreal.SkeletalMesh):
        report[vid] = "IMPORT FAILED"; unreal.log_error("BRNECK import failed %s" % vid); continue
    out = []
    for x in m.get_editor_property("materials"):
        slot = str(x.get_editor_property("material_slot_name"))
        if slot in mats:
            x.set_editor_property("material_interface", mats[slot])
        else:
            unreal.log_error("BRNECK %s: new slot %s" % (vid, slot))
        out.append(x)
    m.set_editor_property("materials", out)
    for k, v in keep.items():
        try:
            m.set_editor_property(k, v)
        except Exception as e:
            unreal.log_warning("BRNECK %s keep %s: %s" % (vid, k, e))
    ok = ss.regenerate_lod(m, nl, False, False)
    eal.save_loaded_asset(m, False)
    after = props(m)
    diff = {k: (before.get(k), after.get(k)) for k in set(before) | set(after) if before.get(k) != after.get(k)}
    report[vid] = {"dest": dest, "lods_ok": ok, "diff": diff}
    unreal.log("BRNECK %s -> %s lods %s diff keys %s" % (vid, dest, ok, sorted(diff)))
json.dump(report, open(os.path.join(D, "import_report_%s.json" % A.get("tag", "x")), "w"), indent=1)
unreal.log("BRNECK import done")
