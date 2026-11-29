# W9 MHGEN: read-only check (run on the mhgen SHADOW, whose Content is the real Content) that every mh_faces.json asset
# loads in BallisticRangeUE: face SKM (LODs, morphs, DNA user data, post-process ABP, chain ref positions), materials,
# grooms / bindings / cards. Writes ue_scripts/mh/out/verify_real.json. No saves.
import json, os
import unreal

OUT = r"C:\Users\confido_employee\ue_scripts\mh\out\verify_real.json"
cfg = json.load(open(r"C:\Users\confido_employee\ue_shadow_dest_mhgen\BallisticRangeUE\Config\BRData\Human\mh_faces.json"))
res = {}
sub = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
for v, e in cfg["variants"].items():
    r = {"missing": []}
    skm = unreal.load_asset(e["face"])
    if skm is None:
        r["missing"].append(e["face"]); res[v] = r; continue
    r["lods"] = [sub.get_num_verts(skm, i) for i in range(sub.get_lod_count(skm))]
    r["morphs"] = len(skm.get_all_morph_target_names())
    ud = skm.get_editor_property("asset_user_data")
    r["user_data"] = [x.get_class().get_name() for x in ud] if ud else []
    abp = skm.get_editor_property("post_process_anim_blueprint")
    r["pp_abp"] = abp.get_path_name() if abp else None
    r["materials"] = {}
    for m in skm.materials:
        mi = m.material_interface
        r["materials"][str(m.material_slot_name)] = mi.get_path_name() if mi else None
        if mi is None:
            r["missing"].append("material " + str(m.material_slot_name))
    for h in e.get("hair", []):
        for k in ("groom", "binding", "cards"):
            if k in h and unreal.load_asset(h[k]) is None:
                r["missing"].append(h[k])
    w = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    act = unreal.get_editor_subsystem(unreal.EditorActorSubsystem).spawn_actor_from_class(unreal.SkeletalMeshActor, unreal.Vector(0, 0, 0))
    c = act.skeletal_mesh_component
    c.set_skeletal_mesh_asset(skm)
    ch = {}
    for b in ["root", "spine_05", "neck_01", "neck_02", "head"]:
        t = c.get_socket_transform(b, unreal.RelativeTransformSpace.RTS_COMPONENT)
        ch[b] = [round(t.translation.x, 3), round(t.translation.y, 3), round(t.translation.z, 3)]
    r["chain_ref"] = ch
    act.destroy_actor()
    res[v] = r
    unreal.log("BRMH verify %s %s" % (v, json.dumps(r)))
json.dump(res, open(OUT, "w"), indent=1)
unreal.log("BRMH verify DONE")
