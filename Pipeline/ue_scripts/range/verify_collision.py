# Walkability / bullet check of the shed area (read-only).  ue-py verify_collision.py
#   capsule overlaps (simple collision = what the CharacterMovement sweeps) on a grid over the shed slab + yard,
#   complex line traces (= bullets) against the shed steel / roof / posts.
import unreal
L = unreal.log
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
V = unreal.Vector
OT = [unreal.ObjectTypeQuery.OBJECT_TYPE_QUERY1]   # WorldStatic
blocked = {}; n = 0; nb = 0
for ix in range(-14, 3):
    for iy in range(-15, 16):
        x = ix * 50.0; y = iy * 100.0
        hit = unreal.SystemLibrary.line_trace_single(world, V(x, y, 400), V(x, y, -200), unreal.TraceTypeQuery.TRACE_TYPE_QUERY1, True, [], unreal.DrawDebugTrace.NONE, True)
        t = hit.to_tuple() if hit else (False,) * 12
        gz = t[4].z if t[0] else 0.0
        if gz > 150:   # under a table / on a prop: skip (not floor)
            gz = 0.0
        acts = unreal.SystemLibrary.capsule_overlap_actors(world, V(x, y, gz + 96), 34.0, 88.0, OT, None, [])
        n += 1
        big = []
        for a in (acts or []):
            o, e = a.get_actor_bounds(False)
            if max(e.x, e.y) > 350 and e.z > 40:
                big.append(a.get_actor_label())
        if big:
            if nb < 4 or nb % 9 == 0:
                L('BRCOLLV   trapped at (%.0f, %.0f, %.0f) by %s' % (x, y, gz, big))
            nb += 1
            for b in big:
                blocked[b] = blocked.get(b, 0) + 1
L('BRCOLLV capsule samples=%d trapped_by_large_meshes=%d %s' % (n, nb, sorted(blocked.items(), key=lambda k: -k[1])[:12]))
ps = V(-120, 0, 100)
acts = unreal.SystemLibrary.capsule_overlap_actors(world, V(-120, 0, 96), 34.0, 88.0, OT, None, [])
L('BRCOLLV player start capsule overlaps: %s' % [a.get_actor_label() for a in (acts or [])])
# bullets (complex traces)
tests = []
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.StaticMeshActor):
    lb = a.get_actor_label()
    if lb.startswith('shed_0_shed_post_front') or lb in ('shed_0_shed_roof', 'shed_0_shed_steel', 'shed_0_shed_wall'):
        o, e = a.get_actor_bounds(False)
        tests.append((lb, o, e))
for lb, o, e in sorted(tests)[:2] + sorted(tests)[-3:]:
    # posts: from 4 m downrange back toward the post; roof / steel / wall: straight up / across from the bench
    start = V(o.x + 400, o.y, o.z + 13) if 'post' in lb else (V(-120, -1300, 60) if lb == 'shed_0_shed_wall' else V(-120, 37, 160))
    end = V(o.x, o.y, o.z + 13) if 'post' in lb else (V(-120, 37, 900) if lb != 'shed_0_shed_wall' else V(-2000, -1300, 60))
    hit = unreal.SystemLibrary.line_trace_single(world, start, end, unreal.TraceTypeQuery.TRACE_TYPE_QUERY1, True, [], unreal.DrawDebugTrace.NONE, True)
    t = hit.to_tuple() if hit else (False,) * 12
    L('BRCOLLV bullet toward %s: hit=%s actor=%s' % (lb, t[0], t[9].get_actor_label() if t[0] and t[9] else None))
L('BRCOLLV_DONE')
