# W13 HAIR: complete the MetaHuman groom LODs in NEW assets (Grooms_W13 beside Grooms; the originals stay untouched).
# Cause: the MHGEN 'Optimized' groom build kept cards only for LOD 1 / 3 and helmet meshes only for LOD 5 / 7, while every groom's
# LOD table selects S S C C C M M M by screen size -> LOD 2, 4 (cards) and 6 (meshes) have no geometry = bald at those sizes.
# The full set of generated cards (CardsMesh_Group0_LOD0..4) and helmets (Helmet_LOD5..7) is on disk next to each groom.
# Fix per groom: copy -> add the missing cards descriptions (LOD 0..4) + helmet meshes (LOD 5..7) from those files (each new entry is a
# copy of an existing one: same material slot / guide type / textures); a hair groom with no cards / helmets at all (m02 buzz cut)
# -> every LOD strands + LOD mode Auto (curve count follows screen coverage). Bindings: copy, re-pointed at the new groom.
# args (env-free): edit MODE below. MODE "dry" = print the plan only; "apply" = create + save the new assets.
import unreal, re, sys
_M = open(r"C:\Users\confido_employee\ue_scripts\hair13\fix_mode.txt").read().strip() if __import__("os").path.exists(r"C:\Users\confido_employee\ue_scripts\hair13\fix_mode.txt") else "dry"
MODE = "apply" if _M.startswith("apply") else "dry"
ONLY = [x for x in _M.split(":", 1)[1].split(",") if x] if ":" in _M else []   # "apply:Eyebrows_,Hair_S_CoilBuzzCut" = only these name prefixes
OUT = r"C:\Users\confido_employee\ue_scripts\hair13\fix_grooms_%s.txt" % MODE
VARIANTS = ["m01h", "f01h", "f03h", "m04h", "m02", "f02", "m03"]
EAL = unreal.EditorAssetLibrary
lines = []
def P(*a):
    s = " ".join(str(x) for x in a); lines.append(s); unreal.log("W13HAIR " + s)
def flush():
    open(OUT, "w").write("\n".join(lines) + "\n")
P("mode", MODE)
for V in VARIANTS:
    src = "/Game/BRHumanMH/%s/MH_%s/Grooms" % (V, V)
    dst = "/Game/BRHumanMH/%s/MH_%s/Grooms_W13" % (V, V)
    paths = [p.split(".")[0] for p in EAL.list_assets(src, recursive=False)]
    names = {p.split("/")[-1]: p for p in paths}
    for p in paths:
        g = unreal.load_asset(p)
        if g is None or g.get_class().get_name() != "GroomAsset":
            continue
        gn = p.split("/")[-1]
        if ONLY and not any(gn.startswith(o) for o in ONLY):
            continue
        cards = list(g.get_editor_property("hair_groups_cards"))
        meshes = list(g.get_editor_property("hair_groups_meshes"))
        lods = list(g.get_editor_property("hair_groups_lod"))
        types = [[str(l.get_editor_property("geometry_type")).split(".")[-1].split(":")[0] for l in gl.get_editor_property("lods")] for gl in lods]
        vis = [[bool(l.get_editor_property("visible")) for l in gl.get_editor_property("lods")] for gl in lods]
        have_c = {(c.get_editor_property("group_index"), c.get_editor_property("lod_index")) for c in cards if c.get_editor_property("imported_mesh")}
        have_m = {(c.get_editor_property("group_index"), c.get_editor_property("lod_index")) for c in meshes if c.get_editor_property("imported_mesh")}
        files_c, files_m = {}, {}
        for n, fp in names.items():
            m1 = re.match(r"^%s_Cards?Mesh_Group(\d+)_LOD(\d+)$" % re.escape(gn), n)
            m2 = re.match(r"^%s_Helmet_LOD(\d+)$" % re.escape(gn), n)
            if m1: files_c[(int(m1.group(1)), int(m1.group(2)))] = fp
            if m2: files_m[(0, int(m2.group(1)))] = fp
        add_c = sorted(k for k in files_c if k not in have_c)
        add_m = sorted(k for k in files_m if k not in have_m)
        # a MESHES LOD with no helmet file (eyebrows): -> CARDS with the group's coarsest cards mesh (brows stay on at range)
        to_cards = []
        for gi, tl in enumerate(types):
            cl = sorted(l for (g2, l) in files_c if g2 == gi)
            for li, t in enumerate(tl):
                if t == "MESHES" and vis[gi][li] and (gi, li) not in have_m and (gi, li) not in files_m and cl:
                    to_cards.append((gi, li, files_c[(gi, cl[-1])]))
        info = list(g.get_editor_property("hair_groups_info"))
        curves = [i.get_editor_property("num_curves") for i in info]
        strands_all = (not files_c and not files_m and not have_c and not have_m and gn.startswith(("Hair_", "Beard_", "Mustache_")))
        P("%s/%s types %s cards have %s add %s | meshes have %s add %s | meshes->cards %s | curves %s%s" % (V, gn, types, sorted(have_c), add_c, sorted(have_m), add_m,
          [(g2, l2, f.split("/")[-1]) for g2, l2, f in to_cards], curves, " | -> ALL STRANDS + AUTO LOD" if strands_all else ""))
        if not add_c and not add_m and not strands_all and not to_cards:
            continue
        # gaps that stay (no file): per group, cards / meshes LODs without geometry after the fix
        for gi, tl in enumerate(types):
            tc = {(g2, l2) for g2, l2, _ in to_cards}
            gaps = [li for li, t in enumerate(tl) if vis[gi][li] and (gi, li) not in tc and ((t == "CARDS" and (gi, li) not in have_c | set(add_c)) or (t == "MESHES" and (gi, li) not in have_m | set(add_m)))]
            if gaps and not strands_all:
                P("   group %d LODs still without geometry: %s" % (gi, gaps))
        if MODE != "apply":
            continue
        np_ = dst + "/" + gn
        if EAL.does_asset_exist(np_):
            EAL.delete_asset(np_)
        d = EAL.duplicate_asset(p, np_)
        if d is None:
            P("   DUPLICATE FAILED", np_); continue
        if add_c:
            dc = list(d.get_editor_property("hair_groups_cards"))
            for (gi, li) in add_c:
                tmpl = [c for c in dc if c.get_editor_property("group_index") == gi and c.get_editor_property("imported_mesh")]
                if not tmpl:
                    tmpl = [c for c in dc if c.get_editor_property("imported_mesh")]
                if not tmpl:
                    P("   no cards template for", gi, li); continue
                c = tmpl[0].copy()
                c.set_editor_property("imported_mesh", unreal.load_asset(files_c[(gi, li)]))
                c.set_editor_property("group_index", gi)
                c.set_editor_property("lod_index", li)
                dc.append(c)
            dc.sort(key=lambda c: (c.get_editor_property("group_index"), c.get_editor_property("lod_index")))
            d.set_editor_property("hair_groups_cards", dc)
        if add_m:
            dm = list(d.get_editor_property("hair_groups_meshes"))
            for (gi, li) in add_m:
                tmpl = [c for c in dm if c.get_editor_property("imported_mesh")]
                if not tmpl:
                    P("   no meshes template for", gi, li); continue
                c = tmpl[0].copy()
                c.set_editor_property("imported_mesh", unreal.load_asset(files_m[(gi, li)]))
                c.set_editor_property("group_index", gi)
                c.set_editor_property("lod_index", li)
                dm.append(c)
            dm.sort(key=lambda c: (c.get_editor_property("group_index"), c.get_editor_property("lod_index")))
            d.set_editor_property("hair_groups_meshes", dm)
        if to_cards:
            dl = list(d.get_editor_property("hair_groups_lod"))
            for (gi, li, fp) in to_cards:
                ls = list(dl[gi].get_editor_property("lods"))
                ls[li].set_editor_property("geometry_type", unreal.GroomGeometryType.CARDS)
                dl[gi].set_editor_property("lods", ls)
            d.set_editor_property("hair_groups_lod", dl)
            dc = list(d.get_editor_property("hair_groups_cards"))
            for (gi, li, fp) in to_cards:
                tmpl = [c for c in dc if c.get_editor_property("group_index") == gi and c.get_editor_property("imported_mesh")]
                c = tmpl[0].copy()
                c.set_editor_property("imported_mesh", unreal.load_asset(fp))
                c.set_editor_property("group_index", gi)
                c.set_editor_property("lod_index", li)
                dc.append(c)
            dc.sort(key=lambda c: (c.get_editor_property("group_index"), c.get_editor_property("lod_index")))
            d.set_editor_property("hair_groups_cards", dc)
        if strands_all:
            dl = list(d.get_editor_property("hair_groups_lod"))
            for gl in dl:
                ls = list(gl.get_editor_property("lods"))
                for l in ls:
                    l.set_editor_property("geometry_type", unreal.GroomGeometryType.STRANDS)
                    l.set_editor_property("visible", True)   # MetaHuman hid this buzz cut beyond LOD 1 (no cards / helmet made for it)
                gl.set_editor_property("lods", ls)
            d.set_editor_property("hair_groups_lod", dl)
            d.set_editor_property("lod_mode", unreal.GroomLODMode.AUTO)
        ok = EAL.save_loaded_asset(d, False)
        # re-read
        d2 = unreal.load_asset(np_)
        rc = sorted((c.get_editor_property("group_index"), c.get_editor_property("lod_index")) for c in d2.get_editor_property("hair_groups_cards") if c.get_editor_property("imported_mesh"))
        rm = sorted((c.get_editor_property("group_index"), c.get_editor_property("lod_index")) for c in d2.get_editor_property("hair_groups_meshes") if c.get_editor_property("imported_mesh"))
        t2 = [[str(l.get_editor_property("geometry_type")).split(".")[-1].split(":")[0][0] for l in gl.get_editor_property("lods")] for gl in d2.get_editor_property("hair_groups_lod")]
        v2 = [["" if l.get_editor_property("visible") else "." for l in gl.get_editor_property("lods")] for gl in d2.get_editor_property("hair_groups_lod")]
        t2 = [[a + b for a, b in zip(x, y)] for x, y in zip(t2, v2)]
        P("   saved %s (%s): types %s cards %s meshes %s lod_mode %s" % (np_, ok, t2, rc, rm, d2.get_editor_property("lod_mode")))
        # binding
        bp = None
        for n, fp in names.items():
            a = unreal.load_asset(fp) if n.find("Binding") >= 0 else None
            if a is not None and a.get_class().get_name() == "GroomBindingAsset" and a.get_editor_property("groom") == g:
                bp = fp; break
        if bp is None:
            P("   no binding found for", gn); continue
        nb = dst + "/" + bp.split("/")[-1]
        if EAL.does_asset_exist(nb):
            EAL.delete_asset(nb)
        b = EAL.duplicate_asset(bp, nb)
        b.set_editor_property("groom", d2)
        okb = EAL.save_loaded_asset(b, False)
        P("   binding %s -> %s (%s) groom %s target %s" % (bp, nb, okb, b.get_editor_property("groom").get_path_name(), b.get_editor_property("target_skeletal_mesh").get_path_name()))
        flush()
P("DONE")
flush()
