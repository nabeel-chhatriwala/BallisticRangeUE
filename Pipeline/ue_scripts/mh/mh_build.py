# W9 MHGEN: per-variant MetaHuman face build in the MHGen project, stage by stage (re-runnable).
#   args: ue_scripts/mh/out/args_build.json {"variants": [...], "stages": [...], "opts": {...}}
#   stages (in this order when listed):
#     create  - new MetaHumanCharacter /Game/BRHumanMH/<v>/MHC_<v> (overwrites)
#     joints  - SetBodyJoints = the BR skeleton of the variant (chain root..head at BR positions -> the face lands in the
#               BR component frame; MHRIG copies the body pose as a delta from the ref pose)
#     fit     - FitStateToTargetVertices(head = out/target_<v>_<target>.json "head_br", alignment NONE): parametric face
#               fitted to the non-rigidly registered BR head (tools/nricp.py)
#     eyes, lashes, skin - creator settings from mh_spec.json
#     dump    - face LOD0 dump (out/face_<v>_B.json) for clay renders / seam work
#     rig     - CLOUD auto-rig (JointsAndBlendShapes by default)        [needs the Epic login]
#     tex     - CLOUD texture sources                                    [needs the Epic login]
#     build   - BuildMetaHuman (Optimized/High, /Game/BRHumanMH/<v>/, common /Game/BRHumanMH/Common)
#   Every stage is logged with its duration in out/build_<v>.txt.
import sys, json, os, time
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib, mhcore
from mhlib import note, step, guard

import mhstages
from mhstages import *  # noqa
A = json.load(open(os.path.join(mhcore.OUT, "args_build.json")))
mhstages.OPTS.update(A.get("opts", {}))
OPTS = mhstages.OPTS
S = mhstages.S
EAL = mhstages.EAL
SPEC = mhstages.SPEC
for v in A["variants"]:
    mhlib.set_result_file("build_%s.txt" % v)
    sp = SPEC["variants"][v]
    src = mhcore.load_src(v)
    pkg = "/Game/BRHumanMH/%s" % v
    name = "MHC_%s%s" % (v, OPTS.get("suffix", ""))
    stages = A["stages"]
    if "create" in stages:
        step("create")
        ch = mhlib.create_character(pkg, name)
    else:
        ch = unreal.load_asset(pkg + "/" + name)
    if ch is None or not S.try_add_object_to_edit(ch):
        note("cannot edit %s" % v)
        continue
    try:
        if "joints" in stages:
            step("joints"); mhcore.set_br_joints(S, ch, src)
        if "fit" in stages:
            step("fit")
            tg = json.load(open(os.path.join(mhcore.OUT, "target_%s_%s.json" % (v, OPTS.get("target", "N1")))))
            mhcore.fit_vertices(S, ch, tg["head_br"], align="NONE", adapt_neck=OPTS.get("adapt_neck", True))
        if "eyes" in stages:
            step("eyes"); stage_eyes(ch, sp)
        if "lashes" in stages:
            step("lashes"); stage_lashes(ch, sp)
        if "skin" in stages:
            step("skin"); stage_skin(ch, sp)
        if "grooms" in stages:
            step("grooms"); guard(stage_grooms, ch, sp)
        if "dump" in stages:
            step("dump"); mhcore.measure(S, ch, v, "B" + OPTS.get("suffix", ""))
        step("save"); EAL.save_loaded_asset(ch, False)
        if "rig" in stages:
            step("rig"); stage_rig(ch); EAL.save_loaded_asset(ch, False)
        if "tex" in stages:
            step("tex"); stage_tex(ch); EAL.save_loaded_asset(ch, False)
        if "build" in stages:
            step("build"); stage_build(ch, v)
    finally:
        step(None)
        S.remove_object_to_edit(ch)
note("DONE")
