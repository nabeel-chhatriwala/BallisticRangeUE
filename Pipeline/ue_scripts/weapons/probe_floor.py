import unreal
L = unreal.log
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
def desc(a):
    c = a.get_component_by_class(unreal.StaticMeshComponent)
    sm = c.static_mesh if c else None
    bs = sm.get_editor_property("body_setup") if sm else None
    o, e = a.get_actor_bounds(False)
    ag = bs.get_editor_property("agg_geom") if bs else None
    return "%s label=%s mesh=%s coll=%s flag=%s boxes=%s convex=%s spheres=%s bounds o=%s e=%s level=%s" % (
        a.get_name(), a.get_actor_label(), sm.get_path_name() if sm else None, c.get_collision_enabled() if c else None,
        bs.get_editor_property("collision_trace_flag") if bs else None, len(ag.get_editor_property("box_elems")) if ag else None, len(ag.get_editor_property("convex_elems")) if ag else None,
        len(ag.get_editor_property("sphyl_elems")) if ag else None, o, e, a.get_level().get_outermost().get_name())
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.StaticMeshActor):
    if a.get_name() in ("StaticMeshActor_1035", "StaticMeshActor_21") or "slab" in a.get_actor_label():
        L("PFLOOR " + desc(a))
# big simple-collision meshes (could trap / float the player)
n = 0
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.StaticMeshActor):
    c = a.static_mesh_component
    if not c or c.get_collision_enabled() == unreal.CollisionEnabled.NO_COLLISION:
        continue
    o, e = a.get_actor_bounds(False)
    if max(e.x, e.y) > 1500 and e.z > 50:
        n += 1
        if n < 15:
            L("PFLOOR big " + desc(a))
L("PFLOOR bigcount %d" % n)
for z0 in (200, 120):
    hit = unreal.SystemLibrary.line_trace_single(world, unreal.Vector(-120, 0, z0), unreal.Vector(-120, 0, -500), unreal.TraceTypeQuery.TRACE_TYPE_QUERY1, True, [], unreal.DrawDebugTrace.NONE, True)
    t = hit.to_tuple()
    L("PFLOOR complex from %d: z=%s actor=%s %s" % (z0, t[4].z, t[9].get_name() if t[9] else None, t[9].get_actor_label() if t[9] else None))
L("PFLOOR DONE")
