# W9 MHGEN: make the assembled grooms game-ready without the MetaHuman actor BP:
#  (1) the groom assets reference the shared Common MI_Hair / MI_Hair_Cards / MI_Hair_Helmet (default colour); the BP
#      swaps in the per-face MI_WI_* instances (hair colour) at runtime -> point the groom material slots at the per-face MIs;
#  (2) long-hair grooms carry hair physics (Niagara StableSprings) that the game does not set up -> simulation off
#      (static styled hair; the old MakeHuman hair cards were static too).
#   args: out/args_post.json {"variants": [...]}  (also called from post_face.py)
import sys, json, os
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib, mhcore
from mhlib import note, guard

EAL = unreal.EditorAssetLibrary


def fix_variant(V):
    root = "/Game/BRHumanMH/%s/MH_%s/Grooms" % (V, V)
    mis = {}
    for p in EAL.list_assets(root, recursive=False):
        nm = p.split("/")[-1].split(".")[0]
        if nm.startswith("MI_WI_"):
            mis[nm] = p.split(".")[0]
    rep = []
    for p in EAL.list_assets(root, recursive=False):
        a = unreal.load_asset(p.split(".")[0])
        if a is None or a.get_class().get_name() != "GroomAsset":
            continue
        gname = p.split("/")[-1].split(".")[0]
        cand = {k: v for k, v in mis.items() if k.startswith("MI_WI_" + gname)}
        if not cand:
            rep.append((gname, "no per-face MIs")); continue

        def pick(suffix_list):
            for suf in suffix_list:
                for k in sorted(cand):
                    if not k.endswith(suf):
                        continue
                    if suf == "_Hair" and (k.endswith("_Facial_Hair") or k.endswith("_Hair_Cards") or k.endswith("_Hair_Helmet")):
                        continue  # the strands slot takes the plain M_hair_v4 instance, not the facial-hair / cards / helmet ones
                    return unreal.load_asset(cand[k])
            return None
        mats = list(a.get_editor_property("hair_groups_materials"))
        changed = []
        for i, m in enumerate(mats):
            slot = str(m.get_editor_property("slot_name"))
            if "Facial" in slot:
                mi = pick(["_Facial_Hair"])
            elif "Cards" in slot:
                mi = pick(["_Hair_Cards", "_Facial_Hair"])
            elif "Helmet" in slot:
                mi = pick(["_Hair_Helmet"])
            else:
                mi = pick(["_Hair", "_Facial_Hair"])
            if mi is not None:
                m.set_editor_property("material", mi)
                mats[i] = m
                changed.append("%s->%s" % (slot, mi.get_name()))
        a.set_editor_property("hair_groups_materials", mats)
        sims = []
        phys = guard(lambda: list(a.get_editor_property("hair_groups_physics")))
        if phys:
            for i, ph in enumerate(phys):
                ss = ph.get_editor_property("solver_settings")
                sims.append(bool(ss.get_editor_property("enable_simulation")))
                ss.set_editor_property("enable_simulation", False)
                ph.set_editor_property("solver_settings", ss)
                phys[i] = ph
            a.set_editor_property("hair_groups_physics", phys)
        EAL.save_loaded_asset(a, False)
        rep.append((gname, changed, "sim before %s" % sims))
    note("groom fix %s" % V, rep=rep)
    return rep


if __name__ == "__main__":
    A = json.load(open(os.path.join(mhcore.OUT, "args_post.json")))
    mhlib.set_result_file("groom_fix.txt")
    for V in A["variants"]:
        guard(fix_variant, V)
    note("DONE")
