# W8 FACE: give every /Game/BRHuman3 head the LOD settings of ITS shipped set (+ Remap Morph Targets) and regenerate the LODs.
# (import_faces.py first run named both copies LODS_Face_LODS_BRHuman, so the second set overwrote the first.)
import unreal, os, sys, time
_D = r"C:\Users\confido_employee\ue_scripts\human3"
eal = unreal.EditorAssetLibrary
T0 = time.time()
import importlib
IF = None
ids = [l.strip() for l in open(os.path.join(_D, "face_list.txt")) if l.strip()]
only = [l.strip() for l in open(os.path.join(_D, "fix_list.txt")) if l.strip()] if os.path.exists(os.path.join(_D, "fix_list.txt")) else ids
AT = unreal.AssetToolsHelpers.get_asset_tools()
ss = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)


# heads whose hair cards are ~30 % of the triangles (f01h afro, f03h ponytail): the reducer keeps the card boundaries, so any
# target below ~the hair share collapses the face itself -> keep LOD2/3 above it
# (rendered A/B 2026-11-29: their LOD2/3 tear the face - cone nose, popped eyes - at 10 %, 25 % and even 45 %, with or without
# morphs, and so do the SHIPPED BRHuman2 heads; LOD1 at 30 % is clean) -> these two heads get only LOD0 + LOD1 (30 %)
# f01h (afro, 19k card tris) is mangled even at 30 % (mouth / nose skewed) -> 60 %
SINGLE_LOD = {"f01h": 1}
HEAVY_HAIR = {"f01h": {1: 0.6, 2: 0.6, 3: 0.6}, "f03h": {1: 0.3, 2: 0.3, 3: 0.3}}


def face_ls(src_root, pct=None, suffix=""):
    old = eal.load_asset(src_root + "/Settings/LODS_BRHuman")
    name = "LODS_Face_" + src_root.split("/")[2] + suffix
    path = "/Game/BRHuman3/Settings/" + name
    ls = eal.load_asset(path) if eal.does_asset_exist(path) else AT.create_asset(name, "/Game/BRHuman3/Settings", unreal.SkeletalMeshLODSettings, None)
    groups = []
    for i, g in enumerate(old.get_editor_property("lod_groups")):
        r = g.get_editor_property("reduction_settings")
        # remap only onto LOD1: at 10 % / 4 % (LOD2/3) the remapped deltas tear the face (cone nose, popped eyes); those LODs
        # are > ~15 m away where a face is ~20 px, so they keep the neutral face
        r.set_editor_property("remap_morph_targets", i == 1)
        # the BRHuman2 heads (subdivided, ~50k tris with hair cards) tear at 10 % / 4 % (LOD2/3: cone nose, popped eyes,
        # with or without morphs); the old set's 50 / 25 / 12 % keeps the face intact
        if src_root.endswith("BRHuman2") and i > 0:
            r.set_editor_property("num_of_triangles_percentage", (pct or {1: 0.5, 2: 0.25, 3: 0.12})[i])
        g.set_editor_property("reduction_settings", r)
        groups.append(g)
    ls.set_editor_property("lod_groups", groups)
    eal.save_loaded_asset(ls, False)
    return ls


cache = {}
for vid in only:
    src = "/Game/BRHuman2" if vid.endswith("h") else "/Game/BRHuman"
    key = src + ("_hair_" + vid if vid in HEAVY_HAIR else "")
    if key not in cache:
        cache[key] = face_ls(src, HEAVY_HAIR.get(vid), ("_Hair" if vid == "f03h" else "_Hair_" + vid) if vid in HEAVY_HAIR else "")
    src = key
    for p in ("/Game/BRHuman3/%s/SKM_BRH_%s_head" % (vid, vid), "/Game/BRHuman3/%s/Sev/SKM_BRH_%s_head_sev" % (vid, vid)):
        m = eal.load_asset(p)
        if m is None:
            unreal.log_warning("BRFACEFIX missing %s" % p)
            continue
        m.set_editor_property("lod_settings", cache[src])
        # f01h: every reduced LOD (30 % and 60 % tried) skews the mouth / nose -> LOD0 only (62k tris; one variant)
        ok = ss.regenerate_lod(m, SINGLE_LOD.get(vid, 2 if vid in HEAVY_HAIR else 4), False, False)
        eal.save_loaded_asset(m, False)
        unreal.log("BRFACEFIX %6.1fs %s -> %s lods %d ok %s" % (time.time() - T0, p, cache[src].get_name(), ss.get_lod_count(m), ok))
unreal.log("BRFACEFIX ALL DONE")
