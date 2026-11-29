# W9 MHCLOTH: read-only dump of today's clothing materials (MI params / textures per variant slot), master settings,
# the BLOOD cloth MF pins and the project's shading path (Substrate / VT). Writes ue_scripts/cloth/dump_today.json.
import unreal, json
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
L = lambda s: unreal.log("MHCLOTH " + s)
OUT = r"C:\Users\confido_employee\ue_scripts\cloth\dump_today.json"
VAR = r"C:\Users\confido_employee\ue_shadow_dest_mhcloth\BallisticRangeUE\Config\BRData\Human\variants.json"
IDS = ["m01h", "f01h", "f03h", "m04h", "m02", "f02", "m03"]
res = {"cvars": {}, "variants": {}, "masters": {}, "mf": {}}
for cv in ("r.Substrate", "r.VirtualTextures", "r.Streaming.PoolSize", "r.VirtualTexturedLightmaps"):
    try:
        res["cvars"][cv] = unreal.SystemLibrary.get_console_variable_int_value(cv)
    except Exception as e:
        res["cvars"][cv] = "err %s" % e
L("cvars %s" % res["cvars"])
V = json.load(open(VAR))["variants"]


def mi_info(mi):
    d = {"path": mi.get_path_name(), "class": mi.get_class().get_name()}
    base = mi.get_base_material() if hasattr(mi, "get_base_material") else None
    d["base"] = base.get_path_name() if base else None
    if isinstance(mi, unreal.MaterialInstance):
        par = mi.get_editor_property("parent")
        d["parent"] = par.get_path_name() if par else None
        d["scalars"] = {str(p.parameter_info.name): p.parameter_value for p in mi.get_editor_property("scalar_parameter_values")}
        d["vectors"] = {str(p.parameter_info.name): [p.parameter_value.r, p.parameter_value.g, p.parameter_value.b, p.parameter_value.a] for p in mi.get_editor_property("vector_parameter_values")}
        d["textures"] = {str(p.parameter_info.name): (p.parameter_value.get_path_name() if p.parameter_value else None) for p in mi.get_editor_property("texture_parameter_values")}
    return d


masters = set()
for v in IDS:
    e = V[v]
    meshes = [("torso", e["body"])] + [(s["name"], s["mesh"]) for s in e["sections"]]
    slots = {}
    for sec, mp in meshes:
        m = unreal.load_asset(mp)
        if not m:
            L("missing mesh %s" % mp); continue
        for sm in m.get_editor_property("materials"):
            sn = str(sm.get_editor_property("material_slot_name"))
            mi = sm.get_editor_property("material_interface")
            if not sn.lower().startswith("cloth") or not mi:
                continue
            ent = slots.setdefault(sn, {"sections": [], "mi": mi_info(mi)})
            ent["sections"].append(sec)
            if ent["mi"].get("base"):
                masters.add(ent["mi"]["base"])
    res["variants"][v] = slots
    L("%s: %s" % (v, {k: (x["mi"]["path"], len(x["sections"])) for k, x in slots.items()}))
for mp in sorted(masters):
    m = unreal.load_asset(mp)
    d = {}
    for k in ("shading_model", "blend_mode", "two_sided", "used_with_skeletal_mesh", "used_with_morph_targets", "tangent_space_normal", "opacity_mask_clip_value"):
        try:
            d[k] = str(m.get_editor_property(k))
        except Exception as ex:
            d[k] = "err"
    try:
        st = MEL.get_statistics(m)
        d["stats"] = {k: str(st.get_editor_property(k)) for k in ("num_pixel_shader_instructions", "num_vertex_shader_instructions", "num_pixel_texture_samples", "num_vertex_texture_samples", "num_virtual_texture_samples", "num_uv_scalars", "num_interpolator_scalars")}
    except Exception as ex:
        d["stats"] = "err %s" % ex
    res["masters"][mp] = d
    L("master %s %s" % (mp, d))
for mfp in ("/Game/BRHuman/Blood/MF_BRB_ClothLayers", "/Game/BRHuman/Blood/MF_BRB_SkinLayers"):
    f = unreal.load_asset(mfp)
    if f:
        try:
            ins = MEL.get_material_function_input_names(f) if hasattr(MEL, "get_material_function_input_names") else None
        except Exception:
            ins = None
        res["mf"][mfp] = {"inputs": [str(x) for x in ins] if ins else None}
for sp in ("/Game/BRHuman/Slice/M_BRS_Cloth", "/Game/BRHuman2/Materials/M_BRH_Cloth", "/Game/BRHuman/Materials/M_BRH_Cloth",
           "/Game/BRHuman2/Materials/M_BRH_Skin", "/Game/BRHuman/Materials/M_BRH_Skin"):
    res["exists_" + sp] = eal.does_asset_exist(sp)
json.dump(res, open(OUT, "w"), indent=1)
L("dump written")
