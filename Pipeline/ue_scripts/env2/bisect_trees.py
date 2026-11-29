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


e = g2u(-75, 1.7, -50); t = g2u(-87, 4, -62)
rot = unreal.MathLibrary.make_rot_from_x(t - e)
W, H = 800, 450
hfov = math.degrees(2 * math.atan(math.tan(math.radians(60) / 2) * W / H))
groups = {"all": [], "no_broad_a": ["Veg_broad_a"], "no_broad_b": ["Veg_broad_b"], "no_cover": ["Veg_MM_"], "no_detail": ["Detail_"]}
for name, hide in groups.items():
    for a in actors:
        vis(a, not any(a.get_actor_label().startswith(h) for h in hide))
    ok = lib.capture_view(world, e, rot, hfov, W, H, 40, "%s/bis_%s.png" % (SH, name))
    L("ENV2B %s ok=%s" % (name, ok))
L("ENV2B DONE")
