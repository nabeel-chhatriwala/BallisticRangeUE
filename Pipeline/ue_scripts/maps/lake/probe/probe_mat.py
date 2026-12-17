# LAKE probe: dump the Custom nodes + parameters of the BRTerrain landscape materials (read-only)
import json, unreal
OUT = "C:/Users/confido_employee/ue_scripts/maps/lake/probe/"
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
res = {}
for p in ("/Game/BRTerrain/M_BRTerrain_Landscape", "/Game/BRTerrain/M_BRTerrain_LandscapeHole", "/Game/Range/Content/Veg2/Grass/LGT_V2_Lawn"):
    a = unreal.load_asset(p)
    if not isinstance(a, unreal.Material):
        res[p] = str(type(a)); continue
    info = {"blend": str(a.get_editor_property("blend_mode")), "nodes": []}
    # expressions via the editor-only property
    try:
        exprs = a.get_editor_property("expressions")
    except Exception as ex:
        exprs = []
        info["err"] = str(ex)
    if not exprs:
        try:
            exprs = MEL.get_material_expressions(a) if hasattr(MEL, "get_material_expressions") else []
        except Exception as ex:
            info["err2"] = str(ex)
    for i, e in enumerate(exprs):
        d = {"cls": e.get_class().get_name()}
        if isinstance(e, unreal.MaterialExpressionCustom):
            d["desc"] = e.get_editor_property("description")
            d["inputs"] = [str(ci.get_editor_property("input_name")) for ci in e.get_editor_property("inputs")]
            fn = OUT + "custom_%s_%d.hlsl" % (p.split("/")[-1], i)
            open(fn, "w").write(e.get_editor_property("code"))
            d["file"] = fn
        for k in ("parameter_name", "texture", "collection"):
            try:
                v = e.get_editor_property(k)
                d[k] = v.get_path_name() if hasattr(v, "get_path_name") else str(v)
            except Exception:
                pass
        info["nodes"].append(d)
    res[p] = info
json.dump(res, open(OUT + "mat_dump.json", "w"), indent=1)
unreal.log("LAKEPROBE done")
