# Collision policy for the Range_Structures meshes (polish agent 2026-11-23).
# The glTF import gives every mesh ONE auto convex hull as simple collision. For concave / spread-out meshes (shed steel
# frame, gutters, wall, conduits, shelves, tables, target stands, a 460 m conductor-wire mesh ...) that hull blocks the
# player in open space (a pawn spawned at the bench was inside several hulls). Policy:
#   - conductor wires / painted slab decals: no collision at all (component NoCollision; bullets fly through wires)
#   - swinging steel target plates (P_Targets_*_PlateMesh): unchanged (thin, convex, moved at runtime)
#   - everything else: Collision Complexity = "Use Complex As Simple" -> walking and bullets use the render triangles
#     (bullet traces were already complex, so hits on the shed are unchanged).
import unreal

NO_COLLISION = ('Conductors', 'shed_slab_decals')
KEEP = ('PlateMesh',)


def apply(world, save_meshes=True, log=unreal.log):
    done = {}
    n_nocol = 0
    for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.StaticMeshActor):
        c = a.static_mesh_component
        sm = c.get_editor_property('static_mesh') if c else None
        if sm is None:
            continue
        name = sm.get_name()
        if any(k in name for k in NO_COLLISION):
            c.set_collision_profile_name('NoCollision')
            c.set_editor_property('can_character_step_up_on', unreal.CanBeCharacterBase.ECB_NO)
            n_nocol += 1
            continue
        if any(k in name for k in KEEP):
            continue
        p = sm.get_path_name()
        if p in done:
            continue
        bs = sm.get_editor_property('body_setup')
        if bs is None:
            done[p] = 'nobody'; continue
        if bs.get_editor_property('collision_trace_flag') != unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE:
            bs.set_editor_property('collision_trace_flag', unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
            if save_meshes:
                unreal.EditorAssetLibrary.save_loaded_asset(sm, False)
            done[p] = 'set'
        else:
            done[p] = 'already'
    n_set = sum(1 for v in done.values() if v == 'set')
    log('BRCOLL meshes complex-as-simple: %d newly set, %d already; %d components NoCollision' % (
        n_set, sum(1 for v in done.values() if v == 'already'), n_nocol))
    return n_set, n_nocol
