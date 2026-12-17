# W13 HAIR: hair material instances per face: parent chain + scalar / vector / texture overrides (why helmet LODs have another colour)
import unreal
OUT = r"C:\Users\confido_employee\ue_scripts\hair13\inspect_mats.txt"
L = []
def P(*a):
    s = " ".join(str(x) for x in a); L.append(s); unreal.log("W13HAIR " + s)
MEL = unreal.MaterialEditingLibrary
for V in ["m01h", "f01h", "f03h", "m04h", "m02", "f02", "m03"]:
    root = "/Game/BRHumanMH/%s/MH_%s/Grooms" % (V, V)
    for p in sorted(unreal.EditorAssetLibrary.list_assets(root, recursive=False)):
        n = p.split("/")[-1].split(".")[0]
        if not n.startswith("MI_WI_Hair_"):
            continue
        mi = unreal.load_asset(p.split(".")[0])
        chain = []
        x = mi
        while x is not None and isinstance(x, unreal.MaterialInstance):
            x = x.get_editor_property("parent"); chain.append(x.get_name() if x else None)
        sc = {}
        for sp in mi.get_editor_property("scalar_parameter_values"):
            sc[str(sp.get_editor_property("parameter_info").get_editor_property("name"))] = round(sp.get_editor_property("parameter_value"), 3)
        ve = {}
        for vp in mi.get_editor_property("vector_parameter_values"):
            c = vp.get_editor_property("parameter_value")
            ve[str(vp.get_editor_property("parameter_info").get_editor_property("name"))] = (round(c.r, 3), round(c.g, 3), round(c.b, 3))
        tx = {}
        for tp in mi.get_editor_property("texture_parameter_values"):
            t = tp.get_editor_property("parameter_value")
            tx[str(tp.get_editor_property("parameter_info").get_editor_property("name"))] = t.get_name() if t else None
        P(V, n, "chain", chain)
        P("    scalars", sc)
        P("    vectors", ve)
        P("    textures", tx)
        # every scalar / vector parameter the material exposes (names), to spot the helmet's colour inputs
        try:
            names = MEL.get_scalar_parameter_names(mi)
            P("    all scalar names", [str(s) for s in names][:60])
            vn = MEL.get_vector_parameter_names(mi)
            P("    all vector names", [str(s) for s in vn][:40])
        except Exception as e:
            P("    names err", e)
open(OUT, "w").write("\n".join(L) + "\n")
