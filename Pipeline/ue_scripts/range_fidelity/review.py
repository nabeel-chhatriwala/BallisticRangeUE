from pathlib import Path
import math
import unreal

root = Path("C:/Users/confido_employee/ue_shots/fidelity")
tag = (root / "pass.txt").read_text().strip()
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
actors = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor)
tod = next(a for a in actors if isinstance(a, unreal.BRTimeOfDay))
tod.apply_preset_values(min(tod.presets or unreal.BRTimeOfDay.default_presets(), key=lambda p: abs(p.hours - 19.0)))
unreal.RangeTerrainEditorLibrary.finish_all_compilation()
def coord(x, h, z):
    return unreal.Vector(-z * 100., x * 100., h * 100.)
views = [
    ("bench", (0., 1.6, 1.2), (1.2,1.3,-80.), 90.),
    ("field", (13.,1.75,-93.), (22.,3.7,-62.), 85.),
    ("yard", (24.,1.65,-56.), (34.,5.,-72.), 78.),
    ("path", (3.,1.60,-5.), (13.,.45,-20.), 80.)]
for name, eye, aim, fov in views:
    eye = coord(*eye)
    orientation = unreal.MathLibrary.make_rot_from_x(coord(*aim) - eye)
    unreal.RangeVegLibrary.regenerate_grass_around(world, [eye], True)
    path = str(root / (tag + "_" + name + ".png"))
    ok = unreal.BRLookDevLibrary.capture_view_ex(world, eye, orientation, fov, 1600, 900, 48, path, 1)
    if not ok: raise RuntimeError(path)
    unreal.log("FIDELITY_CAPTURE " + path)
