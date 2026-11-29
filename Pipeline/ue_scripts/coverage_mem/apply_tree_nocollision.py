# COVERAGE memory pass (2026-11-28): Range_Veg band-0 tree HISMs -> NoCollision (no per-instance physics bodies).
#
# RUN ONLY WITH THE USER'S GAME CLOSED (it re-saves /Game/Maps/Range_Veg in the REAL Content): use apply.sh next to this
# file, which REFUSES to start while any UnrealEditor process runs and waits for free commit:
#     /mnt/c/Users/confido_employee/ue_scripts/coverage_mem/apply.sh            (apply)
#     BRCOVMEM_DRY=1 .../apply.sh                                                 (dry run: log only, no save)
#     BRCOVMEM_UNDO=1 .../apply.sh                                                (undo: QueryAndPhysics again)
# (the env2 run.sh gives up waiting for other editors after ~5 min, so it is not used here.)
# Trade-off LEAD should know: with the bodies gone from CONTENT, a species whose bark model is not built yet (the Nanite
# fir_a / fir_b / broad_a / broad_b models finish ~25 s after load) is not hit by bullets until it is (the runtime-only switch
# instead keeps a species' bodies until its model is ready, so it has no such window, but builds the bodies at load first).
#
# Why it is safe (game code, Destruction/BRCoverageTreeCollision.cpp, coverage.json trees.instanceCollision = "nearBodies"):
#   - bullets hit level trees through COVERAGE's tree-instance grid + the tree models' bark;
#   - everything else meets REAL instance bodies (hidden ISMs, same mesh body setup / object type / responses, read from
#     these components: SetCollisionEnabled keeps the responses) for the trees within 600 m of the player and around fresh
#     impacts / falling pieces; LOD1 / LOD2 bands, grass, flowers, ground cover and understory never had collision.
# Only the collision-enabled flag changes; profile / object type / responses stay as built.
# The game code also switches these components off at level load, species by species once its bark model is ready (frees
# the bodies); this script stops them being created at all (no load-time commit / Chaos build for ~203k bodies).
#
# Only actors labelled Veg_<species> in Range_Veg, only their HISM whose instance_start_cull_distance == 0 (band 0) and whose
# mesh is a tree / shrub mesh (SM_BR_*_LOD0 or SM_Env2_*). Prints one BRCOVMEM line per component + totals.
import os
import unreal

DRY = os.environ.get("BRCOVMEM_DRY", "0") == "1"
UNDO = os.environ.get("BRCOVMEM_UNDO", "0") == "1"
MAP = "/Game/Maps/Range_Veg"
KINDS = ("fir_", "pine_", "broad_", "shrub_", "sapling")
TAG = "BRCovTreeBodies"


def L(s):
    unreal.log("BRCOVMEM " + s)


unreal.EditorLoadingAndSavingUtils.load_map(MAP)
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
n_comp = n_inst = 0
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    lab = a.get_actor_label()
    if not lab.startswith("Veg_") or not any(k in lab for k in KINDS):
        continue
    for c in a.get_components_by_class(unreal.HierarchicalInstancedStaticMeshComponent):
        sm = c.static_mesh
        nm = sm.get_name() if sm else ""
        if c.get_editor_property("instance_start_cull_distance") != 0:
            continue
        if not (nm.endswith("LOD0") or nm.startswith("SM_Env2_")):
            continue
        before = c.get_collision_enabled()
        n = c.get_instance_count()
        tags = [str(t) for t in c.get_editor_property("component_tags")]
        if UNDO:
            if TAG not in tags:
                continue        # never switched off by this script
            if not DRY:
                c.set_editor_property("component_tags", [unreal.Name(t) for t in tags if t != TAG])
                c.set_collision_enabled(unreal.CollisionEnabled.QUERY_AND_PHYSICS)
        elif before != unreal.CollisionEnabled.NO_COLLISION:
            if not DRY:
                # the tag tells the game (BRCoverageTreeCollision.cpp IsTreeBand0) that these are the tree bands whose near
                # bodies it builds; never-colliding foliage (VegU_ understory, grass) stays without collision
                c.set_editor_property("component_tags", [unreal.Name(t) for t in tags] + [unreal.Name(TAG)])
                c.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
        else:
            continue            # already NoCollision and not ours: not a colliding tree band
        L("%s %s n=%d profile %s collision %s -> %s" % (lab, nm, n, c.get_collision_profile_name(), before, c.get_collision_enabled()))
        n_comp += 1
        n_inst += n
L("total %d band-0 tree components, %d instances (%s)" % (n_comp, n_inst, "dry run" if DRY else ("undo" if UNDO else "NoCollision")))
if not DRY:
    ok = False
    for i in range(20):
        ok = unreal.EditorLoadingAndSavingUtils.save_map(world, MAP)
        if ok:
            break
        import time
        L("save retry %d" % i)
        time.sleep(15)
    L("saved %s ok=%s" % (MAP, ok))
L("DONE")
