# read-only audit of the simple collision of the static meshes placed in Range_Structures
import unreal
L = unreal.log
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Structures')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
meshes = {}
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    for c in a.get_components_by_class(unreal.StaticMeshComponent):
        sm = c.get_editor_property('static_mesh')
        if sm is None or isinstance(c, unreal.InstancedStaticMeshComponent):
            continue
        e = meshes.setdefault(sm.get_path_name(), [sm, 0, set(), a.get_actor_label(), c.get_collision_profile_name()])
        e[1] += 1; e[2].add(str(c.get_collision_profile_name()))
for p, (sm, n, profs, lab, _) in sorted(meshes.items()):
    bs = sm.get_editor_property('body_setup')
    if bs is None:
        L('COLAUDIT %s n=%d NO_BODYSETUP' % (p, n)); continue
    g = bs.get_editor_property('agg_geom')
    nc = len(g.get_editor_property('convex_elems')); nb = len(g.get_editor_property('box_elems'))
    ns = len(g.get_editor_property('sphyl_elems')) + len(g.get_editor_property('sphere_elems'))
    b = sm.get_bounding_box(); ext = b.max - b.min
    L('COLAUDIT %s n=%d convex=%d box=%d other=%d flag=%s ext=(%.0f,%.0f,%.0f)cm profiles=%s eg=%s nanite=%s' % (
        p, n, nc, nb, ns, bs.get_editor_property('collision_trace_flag'), ext.x, ext.y, ext.z, ','.join(profs), lab,
        sm.get_editor_property('nanite_settings').enabled))
L('COLAUDIT_DONE %d meshes' % len(meshes))
