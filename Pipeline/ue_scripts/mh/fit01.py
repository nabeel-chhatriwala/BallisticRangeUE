# W9 MHGEN experiment: fit the parametric face model to an MH-topology target (from tools/nricp.py), with/without the BR
# body joints. Args: out/args_fit01.json {"variant", "target", "exps"}.
#   G: fit target (MH frame), SRT          H: set_body_joints(BR) -> fit target (BR frame), NONE
#   I: set_body_joints(BR) -> fit (BR frame), TRANSLATION       J: G, then set_body_joints(BR)
#   Z: identity check: fit the archetype's own vertices (expect no change)
import sys, json, os
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib, mhcore
from mhlib import note, step, guard

A = json.load(open(os.path.join(mhcore.OUT, "args_fit01.json")))
V = A["variant"]; TG = A["target"]; EXPS = A["exps"].split(",")
mhlib.set_result_file("fit01_%s.txt" % V)
S = mhlib.sub()
src = mhcore.load_src(V)
tgt = json.load(open(os.path.join(mhcore.OUT, "target_%s_%s.json" % (V, TG))))
for ex in EXPS:
    step("exp " + ex)
    ch = mhlib.create_character("/Game/BRHumanMH/_dev", "MHC_%s_%s" % (V, ex))
    if not S.try_add_object_to_edit(ch):
        note("add failed"); continue
    try:
        if ex == "Z":
            a0 = json.load(open(os.path.join(mhcore.OUT, "face_%s_A0.json" % V)))
            mhcore.fit_vertices(S, ch, a0["verts"][:24049])
        if ex == "G":
            mhcore.fit_vertices(S, ch, tgt["head"])
        if ex in ("H", "I"):
            mhcore.set_br_joints(S, ch, src)
            mhcore.measure(S, ch, V, ex + "j", dump=False)
            mhcore.fit_vertices(S, ch, tgt["head_br"], align="NONE" if ex == "H" else "TRANSLATION")
        if ex == "J":
            mhcore.fit_vertices(S, ch, tgt["head"])
            mhcore.set_br_joints(S, ch, src)
        mhcore.measure(S, ch, V, ex)
        unreal.EditorAssetLibrary.save_loaded_asset(ch, False)
    finally:
        S.remove_object_to_edit(ch)
step(None)
note("DONE")
