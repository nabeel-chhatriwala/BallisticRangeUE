# W14 KIT: import kitgen GLBs (facade / precast / roof modules + child parts) as Nanite static meshes, give every slot a
# default kit MI, complex-as-simple collision, and write records/modules.json (+ children) for kit.py.
# Args file: ue_scripts/maps/kit/_imp.json {"out_json": "<kitgen modules_out.json>", "only": "<key prefix>", "force": false,
#                                           "probe": false}
import json, os, sys, time
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/kit")
import unreal
import kitlib as K

L, W = unreal.log, unreal.log_warning
eal, AT = K.eal, K.AT
HERE = K.HERE
ARGS = json.load(open(HERE + "/_imp.json"))
OUTJ = ARGS["out_json"]
ONLY = ARGS.get("only", "")
FORCE = bool(ARGS.get("force"))
MATREC = json.load(open(HERE + "/records/materials.json")) if os.path.exists(HERE + "/records/materials.json") else {}
RECP = HERE + "/records/modules.json"
DEFAULT_SLOT = {"Render": "Render/cream/1", "Inner": "Inner", "Stone": "Stone/1", "Frame": "Frame", "Metal": "Metal",
                "Rustic": "Rustic/1", "Precast": "Precast/concrete/1", "Panel": "Panel", "RoofTile": "RoofTile/1", "Slate": "Slate/1",
                "Copper": "Copper", "Concrete": "Concrete/1", "Brick": "Brick", "ClockFace": "ClockFace", "Glass": "Glass",
                "Shutter": "Shutter", "Door": "Door", "Roller": "Roller", "Sign": "Sign",
                "RoofDeck": "RoofDeck", "Paving": "Paving"}


_DLP = "C:/Users/confido_employee/ue_scripts/maps/kit/_deadline.json"
_DEADLINE = (json.load(open(_DLP)).get("import_deadline_epoch") or 1e18) if os.path.exists(_DLP) else 1e18

def folder_for(key):
    fam = key.split("/")[0]
    if fam == "precast":
        return K.KIT + "/Precast/Modules"
    if fam == "roof":
        return K.KIT + "/Facade/Roof"
    return K.KIT + "/Facade/" + fam.capitalize()


def enable_nanite(sm):
    ns = sm.get_editor_property("nanite_settings")
    ns.enabled = True
    try:
        ns.set_editor_property("fallback_relative_error", 0.0)
    except Exception:
        pass
    # The editor subsystem can be unavailable in commandlets. Notify the owning
    # property even on reimport to clear UE 5.8's persisted fast-build flag.
    sm.set_editor_property("nanite_settings", ns, unreal.PropertyAccessChangeNotifyMode.ALWAYS)


def import_glb(path, folder, name):
    """import one GLB; keep only the static mesh (renamed to name), delete the auto-created materials / textures"""
    dest = folder + "/" + name
    t = unreal.AssetImportTask()
    t.set_editor_property("filename", path)
    t.set_editor_property("destination_path", folder + "/_imp_" + name)
    t.set_editor_property("automated", True)
    t.set_editor_property("replace_existing", True)
    t.set_editor_property("save", False)
    AT.import_asset_tasks([t])
    paths = [p.split(".")[0] for p in t.get_editor_property("imported_object_paths")]
    sm = None
    for p in paths:
        a = eal.load_asset(p)
        if isinstance(a, unreal.StaticMesh):
            sm = a
    if sm is None:
        W("KIT import produced no static mesh: %s -> %s" % (path, paths))
        return None, paths
    src = sm.get_path_name().split(".")[0]
    if eal.does_asset_exist(dest):
        # replace an existing (published) module IN PLACE: same asset object / path, so every level reference stays valid.
        # Copy the new mesh description + material slots into the old asset; never consolidate / rename / delete it.
        old = eal.load_asset(dest)
        try:
            desc = sm.get_static_mesh_description(0)
            enable_nanite(old)
            old.set_editor_property("static_materials", list(sm.get_editor_property("static_materials")))
            # Full build. The default fast build skips Nanite and can cache invalid bounds.
            old.build_from_static_mesh_descriptions([desc], False, False)
            nb_new, nb_old = sm.get_bounding_box(), old.get_bounding_box()
            err = max(abs(nb_new.min.x - nb_old.min.x), abs(nb_new.max.y - nb_old.max.y), abs(nb_new.max.z - nb_old.max.z))
            if err > 1.0:
                W("KIT in-place replace %s: bbox mismatch %.1f cm (kept, check)" % (dest, err))
        except Exception as ex:
            W("KIT in-place replace %s FAILED (old mesh kept): %s" % (dest, ex))
            return None, paths
        return old, paths
    eal.rename_asset(src, dest)
    sm = eal.load_asset(dest)
    if sm:
        enable_nanite(sm)
    return sm, paths


def cleanup(folder, name):
    tmp = folder + "/_imp_" + name
    if eal.does_directory_exist(tmp):
        for a in eal.list_assets(tmp, recursive=True, include_folder=False):
            eal.delete_asset(a.split(".")[0])
        eal.delete_directory(tmp)


def setup_mesh(sm, slots_bl):
    bs = sm.get_editor_property("body_setup")
    if bs:
        bs.set_editor_property("collision_trace_flag", unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
    mats = list(sm.get_editor_property("static_materials"))
    names = []
    for i, m in enumerate(mats):
        nm = str(m.get_editor_property("material_slot_name"))
        base = nm.split(".")[0].split("_")[0] if nm else ""
        # Interchange may prefix / suffix slot names; map back to the Blender slot names
        cand = next((s for s in slots_bl if nm == s or nm.startswith(s) or s in nm), base)
        names.append(cand)
        mp = MATREC.get(DEFAULT_SLOT.get(cand, ""), None)
        if mp:
            m.set_editor_property("material_interface", K.load(mp))
        mats[i] = m
    sm.set_editor_property("static_materials", mats)
    sm.modify()
    return names


def bbox_m(sm):
    b = sm.get_bounding_box()
    return [round(b.min.x / 100, 3), round(b.min.y / 100, 3), round(b.min.z / 100, 3)], [round(b.max.x / 100, 3), round(b.max.y / 100, 3),
                                                                                        round(b.max.z / 100, 3)]


def main():
    t0 = time.time()
    data = json.load(open(OUTJ))
    rec = json.load(open(RECP)) if os.path.exists(RECP) else {}
    rec.setdefault("modules", {}); rec.setdefault("children", {})
    jobs = [("modules", k, e) for k, e in sorted(data.get("modules", {}).items()) if k.startswith(ONLY)]
    if not ONLY:
        jobs += [("children", k, e) for k, e in sorted(data.get("children", {}).items())]
    n = 0
    for kind, key, e in jobs:
        if time.time() > _DEADLINE:
            L("KIT import stopped at the deadline (resume with the next run)") if 'L' in globals() else unreal.log("KIT import stopped at the deadline")
            break
        name = e["name"]
        folder = folder_for(key) if kind == "modules" else K.KIT + "/Facade/Parts"
        dest = folder + "/" + name
        if eal.does_asset_exist(dest) and not FORCE and key in rec[kind]:
            continue
        glb = e["file"].replace("/mnt/c/", "C:/")
        sm, paths = import_glb(glb, folder, name)
        if sm is None:
            cleanup(folder, name)
            continue
        slots = setup_mesh(sm, e.get("slots", []))
        K.save(sm)
        cleanup(folder, name)
        mn, mx = bbox_m(sm)
        r = {"mesh": dest, "size": e["size"], "slots": slots, "tris": e.get("tris"), "bbox": [mn, mx]}
        if kind == "modules":
            r["children"] = e.get("children", [])
            r["role"] = e.get("role")
        rec[kind][key] = r
        n += 1
        if n <= 3 or n % 25 == 0:
            L("KIT imported %s %s slots %s bbox %s..%s size %s (%.0fs)" % (kind, key, slots, mn, mx, e["size"], time.time() - t0))
        if n % 20 == 0:
            tmp = RECP + ".tmp"
            json.dump(rec, open(tmp, "w"), indent=1, sort_keys=True)
            os.replace(tmp, RECP)
    tmp = RECP + ".tmp"
    json.dump(rec, open(tmp, "w"), indent=1, sort_keys=True)
    os.replace(tmp, RECP)
    L("KIT IMPORT DONE %d new (%d modules, %d children recorded) in %.0fs" % (n, len(rec["modules"]), len(rec["children"]), time.time() - t0))


main()
