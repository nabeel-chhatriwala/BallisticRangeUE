import unreal
L = unreal.log
V = unreal.Vector
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.StaticMeshActor):
    lb = a.get_actor_label()
    if lb in ('shed_0_shed_post_front0', 'shed_0_shed_post_front3', 'shed_0_shed_gutters', 'shed_0_shed_steel'):
        o, e = a.get_actor_bounds(False)
        c = a.static_mesh_component
        L('PROBE %s origin=%s ext=%s profile=%s enabled=%s' % (lb, o, e, c.get_collision_profile_name(), c.get_collision_enabled()))
        for cx in (True, False):
            for d in (V(1, 0, 0), V(0, 1, 0)):
                s = o - d * 3000; t = o + d * 3000
                hit = unreal.SystemLibrary.line_trace_single(world, s, t, unreal.TraceTypeQuery.TRACE_TYPE_QUERY1, cx, [], unreal.DrawDebugTrace.NONE, True)
                tt = hit.to_tuple() if hit else None
                L('PROBE   complex=%s dir=%s -> %s' % (cx, d, (tt[9].get_actor_label(), tt[4]) if tt and tt[0] else None))
                hits = unreal.SystemLibrary.line_trace_multi(world, s, t, unreal.TraceTypeQuery.TRACE_TYPE_QUERY1, cx, [], unreal.DrawDebugTrace.NONE, True)
                L('PROBE   multi: %s' % [h.to_tuple()[9].get_actor_label() for h in (hits or [])][:8])
