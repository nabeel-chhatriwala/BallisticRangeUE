# re-apply complex-as-simple directly to the meshes whose save failed (file locked by another UE process)
import unreal
L = unreal.log
P = '/Game/Imported/Range/Models/structures/shed/StaticMeshes/'
bad = 0
for n in ['shed_firing_line', 'shed_gutters', 'shed_post_front0', 'shed_post_front1', 'shed_post_front2', 'shed_post_front3', 'shed_post_front4', 'shed_post_front5']:
    sm = unreal.load_asset(P + n)
    bs = sm.get_editor_property('body_setup')
    if bs.get_editor_property('collision_trace_flag') == unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE:
        L('BRCOLLR %s already' % n); continue
    bs.set_editor_property('collision_trace_flag', unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
    ok = unreal.EditorAssetLibrary.save_loaded_asset(sm, False)
    bad += 0 if ok else 1
    L('BRCOLLR %s saved=%s' % (n, ok))
L('BRCOLLR_DONE failed=%d' % bad)
