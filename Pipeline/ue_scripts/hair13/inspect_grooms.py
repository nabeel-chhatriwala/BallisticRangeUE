# W13 HAIR: dump groom LOD / cards / meshes / material settings + bindings of every MH groom (read-only)
import unreal, json, os
OUT = r"C:\Users\confido_employee\ue_scripts\hair13\inspect_grooms.txt"
lines = []
def P(*a):
    s = " ".join(str(x) for x in a); lines.append(s); unreal.log("W13HAIR " + s)
def gp(o, n, d=None):
    try: return o.get_editor_property(n)
    except Exception as e: return d if d is not None else ("<err %s>" % e)
reg = unreal.AssetRegistryHelpers.get_asset_registry()
assets = reg.get_assets_by_path("/Game/BRHumanMH", recursive=True)
grooms = [a for a in assets if str(a.asset_class_path.asset_name) == "GroomAsset"]
binds = [a for a in assets if str(a.asset_class_path.asset_name) == "GroomBindingAsset"]
P("grooms", len(grooms), "bindings", len(binds))
for a in sorted(grooms, key=lambda x: str(x.package_name)):
    g = unreal.load_asset(str(a.package_name))
    P("=== GROOM", a.package_name)
    P("  lod_mode", gp(g, "lod_mode"), "auto_lod_bias", gp(g, "auto_lod_bias"), "min_lod", gp(g, "min_lod"))
    try:
        for i, inf in enumerate(gp(g, "hair_groups_info")):
            P("  info[%d]" % i, "curves", gp(inf, "num_curves"), "guides", gp(inf, "num_guides"), "verts", gp(inf, "num_curve_vertices"), "visible", gp(inf, "is_visible"))
    except Exception as e: P("  info err", e)
    try:
        for gi, gl in enumerate(gp(g, "hair_groups_lod")):
            for li, l in enumerate(gp(gl, "lods")):
                P("  lod g%d l%d" % (gi, li), "type", gp(l, "geometry_type"), "ss %.3f" % gp(l, "screen_size"), "curveDec %.3f" % gp(l, "curve_decimation"),
                  "vertDec %.3f" % gp(l, "vertex_decimation"), "ang", gp(l, "angular_threshold"), "thick", gp(l, "thickness_scale"), "vis", gp(l, "visible"),
                  "bind", gp(l, "binding_type"), "sim", gp(l, "simulation"))
    except Exception as e: P("  lod err", e)
    try:
        for ci, c in enumerate(gp(g, "hair_groups_cards")):
            m = gp(c, "imported_mesh")
            P("  cards[%d]" % ci, "g", gp(c, "group_index"), "lod", gp(c, "lod_index"), "mesh", m.get_path_name() if m else None,
              "guide", gp(c, "guide_type"), "slot", gp(c, "material_slot_name"))
            try:
                t = gp(c, "textures"); P("     tex", t)
            except Exception as e: P("     tex err", e)
            if m:
                try: P("     mesh tris lod0", m.get_num_triangles(0) if hasattr(m, "get_num_triangles") else "?", "lods", m.get_num_lods())
                except Exception as e: P("     mesh err", e)
    except Exception as e: P("  cards err", e)
    try:
        for mi, c in enumerate(gp(g, "hair_groups_meshes")):
            m = gp(c, "imported_mesh")
            P("  meshes[%d]" % mi, "g", gp(c, "group_index"), "lod", gp(c, "lod_index"), "mesh", m.get_path_name() if m else None, "slot", gp(c, "material_slot_name"))
    except Exception as e: P("  meshes err", e)
    try:
        for mi, c in enumerate(gp(g, "hair_groups_materials")):
            m = gp(c, "material")
            P("  mat[%d]" % mi, "slot", gp(c, "slot_name"), m.get_path_name() if m else None)
    except Exception as e: P("  mats err", e)
    try:
        for ri, r in enumerate(gp(g, "hair_groups_rendering")):
            P("  rend[%d]" % ri, gp(r, "material_slot_name"), gp(r, "geometry_settings"))
    except Exception as e: P("  rend err", e)
    try:
        for ri, r in enumerate(gp(g, "hair_groups_physics")):
            P("  phys[%d] sim" % ri, gp(gp(r, "solver_settings"), "enable_simulation"))
    except Exception as e: P("  phys err", e)
for a in sorted(binds, key=lambda x: str(x.package_name)):
    b = unreal.load_asset(str(a.package_name))
    gr = gp(b, "groom"); tg = gp(b, "target_skeletal_mesh"); sr = gp(b, "source_skeletal_mesh")
    P("=== BIND", a.package_name, "groom", gr.get_path_name() if gr else None, "target", tg.get_path_name() if tg else None,
      "source", sr.get_path_name() if sr else None, "type", gp(b, "groom_binding_type"), "npts", gp(b, "num_interpolation_points"), "match", gp(b, "matching_section"))
    try:
        for gi, x in enumerate(gp(b, "group_infos")):
            P("  ginfo[%d]" % gi, "ren roots", gp(x, "ren_root_count"), "ren lods", gp(x, "ren_lod_count"), "sim roots", gp(x, "sim_root_count"), "sim lods", gp(x, "sim_lod_count"))
    except Exception as e: P("  ginfo err", e)
    if tg:
        try: P("  target lods", tg.get_lod_num() if hasattr(tg, "get_lod_num") else unreal.EditorSkeletalMeshLibrary.get_lod_count(tg))
        except Exception as e: P("  target lod err", e)
open(OUT, "w").write("\n".join(lines) + "\n")
P("DONE")
