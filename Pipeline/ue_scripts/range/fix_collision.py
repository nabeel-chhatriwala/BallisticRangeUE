# Apply collision_policy to the existing /Game/Maps/Range_Structures (meshes + NoCollision components) and save it.
#   ue-py fix_collision.py      (build_structures.py applies the same policy on a full rebuild)
import sys, unreal
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/range')
import collision_policy
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Structures')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
collision_policy.apply(world)
ok = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).save_current_level()
unreal.log('BRCOLL saved Range_Structures ok=%s' % ok)
