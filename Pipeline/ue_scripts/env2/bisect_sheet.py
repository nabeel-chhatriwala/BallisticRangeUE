# ENV2: bisect the stretched sheet: capture the path_prints view with different levels / actor groups hidden
import math, unreal
L = unreal.log
lib = unreal.RangeTerrainEditorLibrary
V = unreal.Vector
SH = "C:/Users/confido_employee/ue_shots/env2"
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
actors = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor)
unreal.SystemLibrary.execute_console_command(world, "r.TextureStreaming 0")


def g2u(x, y, z):
    return V(-z * 100.0, x * 100.0, y * 100.0)


def lvl(a):
    return a.get_outer().get_outermost().get_name().split("/")[-1] if a.get_outer() else ""


def vis(a, on):
    a.set_is_temporarily_hidden_in_editor(not on)
    for c in a.get_components_by_class(unreal.PrimitiveComponent):
        c.set_visibility(on)


e = g2u(-11.5, 1.2, -12.0); t = g2u(-10.6, 0.0, -17.0)
rot = unreal.MathLibrary.make_rot_from_x(t - e)
W, H = 800, 450
hfov = math.degrees(2 * math.atan(math.tan(math.radians(60) / 2) * W / H))
groups = {
    "noB0": lambda a: a.get_actor_label() != "Berm_0",
    "noB1": lambda a: a.get_actor_label() != "Berm_1",
    "noB2": lambda a: a.get_actor_label() != "Berm_2",
}
for b in ["Berm_0", "Berm_1", "Berm_2"]:
    for a in actors:
        if a.get_actor_label() == b:
            sm = a.static_mesh_component.static_mesh
            ns = sm.get_editor_property("nanite_settings")
            L("ENV2B %s mesh=%s nanite=%s verts=%d tris=%d" % (b, sm.get_path_name(), ns.enabled, sm.get_num_vertices(0), sm.get_num_triangles(0)))
for name, keep in groups.items():
    for a in actors:
        vis(a, bool(keep(a)))
    ok = lib.capture_view(world, e, rot, hfov, W, H, 16, "%s/sheet_%s.png" % (SH, name))
    L("ENV2B %s ok=%s" % (name, ok))
for a in actors:
    vis(a, True)
unreal.SystemLibrary.execute_console_command(world, "r.Nanite 0")
ok = lib.capture_view(world, e, rot, hfov, W, H, 16, "%s/sheet_nonanite.png" % SH)
L("ENV2B DONE")
