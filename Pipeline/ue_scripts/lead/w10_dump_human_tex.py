# LEAD W10 diag: texture resolution + compression + LOD bias of every texture used by the game's human variants
# (body sections, clothing, MetaHuman face) and vertex counts of the meshes.
import unreal, json
OUT = r"C:\Users\confido_employee\ue_scripts\lead\w10_human_tex.json"
vj = json.load(open(r"C:\Users\confido_employee\BallisticRangeUE\Config\BRData\Human\variants.json"))
V = vj.get("variants", vj)
roster = ["m01h", "f01h", "f03h", "m04h", "m02", "f02", "m03"]
res = {}
seen = {}
def tex_info(t):
    p = t.get_path_name()
    if p in seen: return seen[p]
    try:
        w = t.blueprint_get_size_x(); h = t.blueprint_get_size_y()
    except Exception:
        w = h = -1
    info = {"w": w, "h": h, "lodbias": t.get_editor_property("lod_bias"),
            "group": str(t.get_editor_property("lod_group")), "comp": str(t.get_editor_property("compression_settings")),
            "maxsize": t.get_editor_property("max_texture_size"), "neverstream": t.get_editor_property("never_stream")}
    seen[p] = info
    return info
def mat_textures(m):
    out = {}
    try:
        cur = m
        while isinstance(cur, unreal.MaterialInstance):
            for tp in cur.get_editor_property("texture_parameter_values"):
                t = tp.get_editor_property("parameter_value")
                if t and isinstance(t, unreal.Texture2D):
                    out.setdefault(t.get_path_name(), dict(tex_info(t), param=str(tp.get_editor_property("parameter_info").get_editor_property("name"))))
            cur = cur.get_editor_property("parent")
        if isinstance(cur, unreal.Material):
            for t in unreal.MaterialEditingLibrary.get_used_textures(cur):
                if t and isinstance(t, unreal.Texture2D) and t.get_path_name() not in out:
                    out[t.get_path_name()] = dict(tex_info(t), param="(base default)")
    except Exception as e:
        out["err"] = str(e)[:200]
    return out
def mesh_info(path):
    sk = unreal.load_asset(path)
    if not sk: return {"missing": path}
    d = {"mats": {}}
    try:
        d["verts_lod0"] = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem).get_num_verts(sk, 0)
    except Exception as e:
        d["verts_lod0"] = str(e)[:80]
    for sm in sk.get_editor_property("materials"):
        mi = sm.get_editor_property("material_interface")
        if mi:
            d["mats"][str(sm.get_editor_property("material_slot_name"))] = {"mi": mi.get_path_name(), "tex": mat_textures(mi)}
    return d
for v in roster:
    e = V[v]; r = {"body": mesh_info(e["body"]), "sections": {}}
    for s in e["sections"]:
        r["sections"][s["name"]] = mesh_info(s["mesh"])
    res[v] = r
cj = json.load(open(r"C:\\Users\\confido_employee\\BallisticRangeUE\\Config\\BRData\\Human\\clothing.json"))
cl = {}
for v in roster:
    for blk in (cj.get("variants", {}).get(v, {}), cj.get("skin", {}).get("variants", {}).get(v, {})):
        for slot, mp in blk.get("slots", {}).items():
            mi = unreal.load_asset(mp)
            if mi: cl[v + ":" + slot] = {"mi": mp, "tex": mat_textures(mi)}
res["_clothing_overrides"] = cl
json.dump({"variants": res, "textures": seen}, open(OUT, "w"), indent=1)
big = sorted(seen.items(), key=lambda kv: -kv[1]["w"])
unreal.log("W10DUMP textures %d; >=4k %d; 2k %d; <=1k %d" % (len(seen), sum(1 for k, i in seen.items() if i["w"] >= 4096),
          sum(1 for k, i in seen.items() if 2048 <= i["w"] < 4096), sum(1 for k, i in seen.items() if 0 < i["w"] <= 1024)))
