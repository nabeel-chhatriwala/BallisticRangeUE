# WORLD3: shed_roof stays NON-Nanite (re-tested 2026-11-23 17:5x: Nanite build renders nothing, see ue_shots/world3/*_nrm.png)
import unreal
SUB = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem) or unreal.StaticMeshEditorSubsystem()
m = unreal.load_asset("/Game/Imported/Range/Models/structures/shed/StaticMeshes/shed_roof")
ns = m.get_editor_property("nanite_settings"); ns.enabled = False
SUB.set_nanite_settings(m, ns, True); m.modify(); unreal.EditorAssetLibrary.save_loaded_asset(m, False)
unreal.log("W3ROOF nanite=%s" % m.get_editor_property("nanite_settings").enabled)
