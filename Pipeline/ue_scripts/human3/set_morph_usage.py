# W8 FACE: the face-rigged heads carry morph targets, and a material drawn on a morph-target mesh needs the usage flag
# bUsedWithMorphTargets ("missing usage flag MorphTargets! Default Material will be used in game" otherwise). Set it on the master
# materials of every material the /Game/BRHuman3 heads use (the BRHuman / BRHuman2 head masters). Graph untouched.
import unreal, os
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
D = r"C:\Users\confido_employee\ue_scripts\human3"
ids = [l.strip() for l in open(os.path.join(D, "face_list.txt")) if l.strip()]
masters = {}
for vid in ids:
    for p in ("/Game/BRHuman3/%s/SKM_BRH_%s_head" % (vid, vid), "/Game/BRHuman3/%s/Sev/SKM_BRH_%s_head_sev" % (vid, vid)):
        m = eal.load_asset(p)
        if m is None:
            continue
        for sm in m.get_editor_property("materials"):
            mi = sm.get_editor_property("material_interface")
            if mi is None:
                continue
            base = mi.get_base_material()
            masters[base.get_path_name()] = base
for path, mat in sorted(masters.items()):
    before = mat.get_editor_property("used_with_morph_targets")
    if not before:
        mat.set_editor_property("used_with_morph_targets", True)
        MEL.recompile_material(mat)
        eal.save_loaded_asset(mat, False)
    unreal.log("BRFACEUSAGE %s used_with_morph_targets %s -> %s" % (path, before, mat.get_editor_property("used_with_morph_targets")))
unreal.log("BRFACEUSAGE ALL DONE %d masters" % len(masters))
