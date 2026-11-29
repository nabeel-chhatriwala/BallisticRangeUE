# LEAD 2026-11-29: SLICE / GORE human materials can land on the morph-target (face-rigged) heads -> need bUsedWithMorphTargets.
import unreal
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
paths = ["/Game/BRHuman/Blood/M_BRG_%s" % n for n in ("Bone", "Cap", "Flesh", "Organ")] + \
        ["/Game/BRHuman/Slice/M_BRS_%s" % n for n in ("Cloth", "Skin", "Wet")]
for p in paths:
    m = eal.load_asset(p)
    if m is None:
        unreal.log_warning("BRFACEIMP missing %s" % p); continue
    if not isinstance(m, unreal.Material):
        m = m.get_base_material()
    before = m.get_editor_property("used_with_morph_targets")
    if not before:
        m.set_editor_property("used_with_morph_targets", True)
        MEL.recompile_material(m)
        eal.save_loaded_asset(m, False)
    unreal.log("BRFACEIMP %s used_with_morph_targets %s -> %s" % (m.get_path_name(), before, m.get_editor_property("used_with_morph_targets")))
unreal.log("BRFACEIMP ALL DONE")
