# Side-by-side test row (not saved): Nanite species mesh vs non-Nanite copy, rendered offscreen in Range_Main.
import math, unreal
L = unreal.log
lib = unreal.RangeTerrainEditorLibrary
eal = unreal.EditorAssetLibrary
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
V = unreal.Vector
g2u = lambda x, y, z: V(-z * 100.0, x * 100.0, y * 100.0)
SP = ["fir_a", "pine_a", "broad_a", "broad_b", "shrub_a", "sapling"]
for i, sp in enumerate(SP):
    for j, path in enumerate(["/Game/Range/Content/Veg/SM_BR_%s" % sp, "/Game/Range/Content/Test/SM_BR_%s_NN" % sp,
                              "/Game/Range/Content/Test/SM_BR_%s_PA" % sp, "/Game/Range/Content/Test/SM_BR_%s_VX" % sp]):
        a = eas.spawn_actor_from_class(unreal.StaticMeshActor, g2u(40 + 22 * i, 0.0, -45 - 16 * j), unreal.Rotator(0, 0, 90))
        a.static_mesh_component.set_static_mesh(eal.load_asset(path))
sun = [a for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor) if a.get_actor_label() == "Sun"]
for name, eye, tgt, vfov in [("vt_side", (20, 7, -69), (100, 6, -69), 80.0), ("vt_side_far", (-60, 9, -69), (100, 6, -69), 50.0)]:
    e = g2u(*eye); t = g2u(*tgt)
    W, H = 1600, 900
    hfov = math.degrees(2 * math.atan(math.tan(math.radians(vfov) / 2) * W / H))
    ok = lib.capture_view(world, e, unreal.MathLibrary.make_rot_from_x(t - e), hfov, W, H, 48, "C:/Users/confido_employee/ue_shots/range/%s.png" % name)
    L("VTC %s %s" % (name, ok))
