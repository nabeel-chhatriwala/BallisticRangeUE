# W9 MHCLOTH: MI_BRHC_<v>_skin_mh = MI_BRHC_<v>_skin with Tint x mh_faces.json variants.<v>.bodyTintLinear (W9 MHGEN: MetaHuman neck-band
# albedo / BR body neck albedo). Used only while the MetaHuman face is on (clothing.json skin.variants.<v>.slotsMH). Re-run when MHGEN
# adds variants.
import unreal, json, os
L = lambda s: unreal.log("MHCLOTH " + s)
MEL = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary
SCR = r"C:\Users\confido_employee\ue_scripts\cloth"
MH = r"C:\Users\confido_employee\BallisticRangeUE\Config\BRData\Human\mh_faces.json"
mh = json.load(open(MH))["variants"]
out = {}
for v, e in mh.items():
    bt = e.get("bodyTintLinear")
    src = "/Game/BRHumanCloth/%s/MI_BRHC_%s_skin" % (v, v)
    if not bt or v.startswith("_") or not eal.does_asset_exist(src):
        continue
    dst = src + "_mh"
    if eal.does_asset_exist(dst):
        eal.delete_asset(dst)
    mi = eal.duplicate_asset(src, dst)
    cur = [1.0, 1.0, 1.0, 1.0]
    for p in mi.get_editor_property("vector_parameter_values"):
        if str(p.parameter_info.name) == "Tint":
            c = p.parameter_value; cur = [c.r, c.g, c.b, c.a]
    MEL.set_material_instance_vector_parameter_value(mi, "Tint", unreal.LinearColor(cur[0] * bt[0], cur[1] * bt[1], cur[2] * bt[2], 1.0))
    MEL.update_material_instance(mi)
    eal.save_loaded_asset(mi, False)
    out[v] = dst
    L("skin mh %s: Tint %s x %s" % (v, cur[:3], bt))
json.dump(out, open(os.path.join(SCR, "built_skin_mh.json"), "w"), indent=1)
