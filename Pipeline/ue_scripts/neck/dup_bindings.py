# W9 NECK (MHGen): shadow-test copies of a face's groom bindings, targeting the scratch face /Game/BRHumanNeck/<v>/...
import unreal, json, os
OUT = r"C:\Users\confido_employee\ue_scripts\neck\out"
EAL = unreal.EditorAssetLibrary
res = {}
for V in json.load(open(os.path.join(OUT, "args_seam.json")))["variants"]:
    face = unreal.load_asset("/Game/BRHumanNeck/%s/SKM_MHC_%s_FaceMesh" % (V, V))
    root = "/Game/BRHumanMH/%s/MH_%s/Grooms" % (V, V)
    out = []
    for p in EAL.list_assets(root, recursive=False):
        p = p.split(".")[0]
        if not p.endswith("_Binding"):
            continue
        dst = "/Game/BRHumanNeck/%s/%s" % (V, p.split("/")[-1])
        if EAL.does_asset_exist(dst):
            unreal.log("BRNECK binding exists %s" % dst); continue
        b = EAL.duplicate_asset(p, dst)
        b.set_editor_property("target_skeletal_mesh", face)
        try:
            b.modify(); b.post_edit_change()
        except Exception as e:
            unreal.log_warning("BRNECK post_edit_change %s" % e)
        EAL.save_loaded_asset(b, False)
        out.append({"src": p, "dst": dst, "target": b.get_editor_property("target_skeletal_mesh").get_path_name()})
    res[V] = out
    unreal.log("BRNECK bindings %s %s" % (V, [o["dst"] for o in out]))
json.dump(res, open(os.path.join(OUT, "dup_bindings.json"), "w"), indent=1)
