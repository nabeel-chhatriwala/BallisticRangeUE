# W8 FACE: import the face-rigged heads (ARKit 52 + Meta 15 visemes as morph targets) into /Game/BRHuman3/<id>/ (NEW content
# only; the shipped heads in /Game/BRHuman[2]/<id>/ stay as they are = rollback). Run on the face shadow:
#   ue_scripts/human3/fx.sh py import_faces.py
# Per variant: SKM_BRH_<id>_head (+ Sev/SKM_BRH_<id>_head_sev for a severed head), same skeleton SK_BRHuman, the shipped
# head's material instances by slot name (so skin / eyes / hair / BloodMask / WoundMask behave exactly as before), the
# shipped head's physics asset (bounds), LODs from a copy of the shipped LOD settings with "Remap Morph Targets" on (so the
# face keeps moving on LOD1-3). Report: ue_assets_human3/import_faces.json.
import unreal, json, os, time
L = unreal.log
W = unreal.log_warning
eal = unreal.EditorAssetLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
SRC = r"C:\Users\confido_employee\ue_assets_human3"
ROOT = "/Game/BRHuman3"
SKEL = "/Game/BRHuman/Skeleton/SK_BRHuman"
T0 = time.time()
unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX false")
_D = r"C:\Users\confido_employee\ue_scripts\human3"
_L = os.path.join(_D, "face_import_list.txt") if os.path.exists(os.path.join(_D, "face_import_list.txt")) else os.path.join(_D, "face_list.txt")
IDS = [l.strip() for l in open(_L) if l.strip() and not l.startswith("#")]


def log(s):
    L("BRFACEIMP %6.1fs %s" % (time.time() - T0, s))


def src_dir(vid):
    return ("/Game/BRHuman2/" if vid.endswith("h") else "/Game/BRHuman/") + vid


def import_skm(fbx, dest, name, skeleton):
    t = unreal.AssetImportTask()
    t.filename = fbx; t.destination_path = dest; t.destination_name = name
    t.automated = True; t.replace_existing = True; t.save = False
    o = unreal.FbxImportUI()
    o.import_mesh = True; o.import_as_skeletal = True; o.import_animations = False; o.import_materials = False; o.import_textures = False
    o.create_physics_asset = False
    o.mesh_type_to_import = unreal.FBXImportType.FBXIT_SKELETAL_MESH
    o.skeleton = skeleton
    sm = o.skeletal_mesh_import_data
    sm.set_editor_property("import_morph_targets", True)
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
    mesh = eal.load_asset(dest + "/" + name)
    if not isinstance(mesh, unreal.SkeletalMesh):
        W("BRFACEIMP import failed %s -> %s" % (fbx, name))
        return None
    return mesh


def copy_materials(old, new):
    by_slot = {}
    for m in old.get_editor_property("materials"):
        by_slot[str(m.get_editor_property("material_slot_name"))] = m.get_editor_property("material_interface")
    out = []
    miss = []
    for m in new.get_editor_property("materials"):
        slot = str(m.get_editor_property("material_slot_name"))
        mi = by_slot.get(slot)
        if mi is None:
            miss.append(slot)
        else:
            m.set_editor_property("material_interface", mi)
        out.append(m)
    new.set_editor_property("materials", out)
    return miss


def face_lod_settings(old_lodset):
    """copy of the shipped LOD settings with Remap Morph Targets on every reduced LOD"""
    if old_lodset is None:
        return None
    # unique per source set: both shipped sets name their settings LODS_BRHuman (in /Game/BRHuman/Settings and /Game/BRHuman2/Settings)
    name = "LODS_Face_" + old_lodset.get_path_name().split("/")[2]
    path = ROOT + "/Settings/" + name
    ls = eal.load_asset(path) if eal.does_asset_exist(path) else AT.create_asset(name, ROOT + "/Settings", unreal.SkeletalMeshLODSettings, None)
    groups = []
    for i, g in enumerate(old_lodset.get_editor_property("lod_groups")):
        r = g.get_editor_property("reduction_settings")
        try:
            r.set_editor_property("remap_morph_targets", i == 1)   # LOD2/3 remaps tear the face (see fix_lods.py)
        except Exception as e:
            W("BRFACEIMP remap_morph_targets: %s" % e)
        g.set_editor_property("reduction_settings", r)
        groups.append(g)
    ls.set_editor_property("lod_groups", groups)
    eal.save_loaded_asset(ls, False)
    return ls


def setup_lods(mesh, lodset, nlods):
    ss = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
    if lodset is not None:
        mesh.set_editor_property("lod_settings", lodset)
    ok = ss.regenerate_lod(mesh, nlods, False, False)
    return ok, ss.get_lod_count(mesh)


def main():
    skel = eal.load_asset(SKEL)
    rep = {}
    lodcache = {}
    for vid in IDS:
        D = ROOT + "/" + vid
        S = src_dir(vid)
        r = {}
        for kind, fbx, dest, name, old_path in (
                ("head", "BRH_%s_head.fbx" % vid, D, "SKM_BRH_%s_head" % vid, S + "/SKM_BRH_%s_head" % vid),
                ("head_sev", "BRH_%s_head_sev.fbx" % vid, D + "/Sev", "SKM_BRH_%s_head_sev" % vid, S + "/Sev/SKM_BRH_%s_head_sev" % vid)):
            old = eal.load_asset(old_path)
            f = os.path.join(SRC, vid, fbx)
            if old is None or not os.path.exists(f):
                W("BRFACEIMP %s: missing %s or %s" % (vid, old_path, f))
                continue
            mesh = import_skm(f, dest, name, skel)
            if mesh is None:
                continue
            miss = copy_materials(old, mesh)
            pa = old.get_editor_property("physics_asset")
            if pa is not None:
                mesh.set_editor_property("physics_asset", pa)
            old_ls = old.get_editor_property("lod_settings")
            key = old_ls.get_path_name() if old_ls else None
            if key not in lodcache:
                lodcache[key] = face_lod_settings(old_ls)
            ss = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
            nold = ss.get_lod_count(old)
            ok, n = setup_lods(mesh, lodcache[key], max(1, nold))
            eal.save_loaded_asset(mesh, False)
            morphs = [str(m.get_name()) for m in mesh.get_editor_property("morph_targets")]
            r[kind] = {"asset": mesh.get_path_name(), "morphs": len(morphs), "lods": n, "oldLods": nold, "lodOk": bool(ok),
                       "missingSlots": miss, "pa": pa.get_path_name() if pa else None,
                       "lodSettings": lodcache[key].get_path_name() if lodcache[key] else None}
            log("%s %s: %s" % (vid, kind, r[kind]))
        rep[vid] = r
    json.dump(rep, open(os.path.join(SRC, "import_faces.json"), "w"), indent=1)
    log("ALL DONE %d variants" % len(rep))


main()
