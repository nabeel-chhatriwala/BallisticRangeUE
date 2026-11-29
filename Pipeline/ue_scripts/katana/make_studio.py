# builds /Game/Melee/Katana/L_KatanaStudio : the katana floating in front of a neutral grey backdrop, key sun + sky, manual exposure, a camera.
import unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
els = unreal.EditorLevelLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
MEL = unreal.MaterialEditingLibrary
MAP = "/Game/Melee/Katana/L_KatanaStudio"
# neutral grey material
mp = "/Game/Melee/Katana/M_Katana_StudioGrey"
if eal.does_asset_exist(mp):
    eal.delete_asset(mp)
gm = AT.create_asset("M_Katana_StudioGrey", "/Game/Melee/Katana", unreal.Material, unreal.MaterialFactoryNew())
c = MEL.create_material_expression(gm, unreal.MaterialExpressionConstant3Vector, -400, 0)
c.set_editor_property("constant", unreal.LinearColor(0.30, 0.30, 0.31, 1))
MEL.connect_material_property(c, "", unreal.MaterialProperty.MP_BASE_COLOR)
r = MEL.create_material_expression(gm, unreal.MaterialExpressionConstant, -400, 100)
r.set_editor_property("r", 0.85)
MEL.connect_material_property(r, "", unreal.MaterialProperty.MP_ROUGHNESS)
MEL.recompile_material(gm)
eal.save_asset(mp)

if eal.does_asset_exist(MAP):
    eal.delete_asset(MAP)
unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).new_level(MAP)
def spawn(cls, loc=(0, 0, 0), rot=(0, 0, 0)):
    return els.spawn_actor_from_class(cls, unreal.Vector(*loc), unreal.Rotator(rot[2], rot[1], rot[0]))   # Rotator(roll, pitch, yaw)
grey = eal.load_asset(mp)
sm = eal.load_asset("/Game/Melee/Katana/SM_Katana")
a = spawn(unreal.StaticMeshActor, (0, 0, 120))
a.set_actor_label("Katana")
a.static_mesh_component.set_static_mesh(sm)
a.static_mesh_component.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
sy = spawn(unreal.StaticMeshActor, (0, 0, 96))
sy.set_actor_label("Saya")
sy.static_mesh_component.set_static_mesh(eal.load_asset("/Game/Melee/Katana/SM_Katana_Saya"))
def shape(label, mesh, loc, scale):
    s = spawn(unreal.StaticMeshActor, loc)
    s.set_actor_label(label)
    s.static_mesh_component.set_static_mesh(eal.load_asset(mesh))
    s.static_mesh_component.set_material(0, grey)
    s.set_actor_scale3d(unreal.Vector(*scale))
shape("Floor", "/Engine/BasicShapes/Plane", (0, 0, 40), (80, 80, 1))
shape("Backdrop", "/Engine/BasicShapes/Cube", (0, 100, 150), (100, 0.5, 40))
shape("BackdropFront", "/Engine/BasicShapes/Cube", (0, -320, 150), (100, 0.5, 40))   # behind the camera: the polished flats of the blade reflect it
for lbl in ("BackdropFront",):
    for act in unreal.EditorLevelLibrary.get_all_level_actors():
        if act.get_actor_label() == lbl:
            act.static_mesh_component.set_cast_shadow(False)
sun = spawn(unreal.DirectionalLight, (0, 0, 300), (65, -42, 0))     # yaw 65 / pitch -42: lit from the camera side
sun.light_component.set_editor_property("intensity", 12.0)
sky = spawn(unreal.SkyLight, (0, 0, 300))
sky.light_component.set_editor_property("real_time_capture", True)
sky.light_component.set_editor_property("intensity", 1.6)
spawn(unreal.SkyAtmosphere, (0, 0, 0))
pp = spawn(unreal.PostProcessVolume, (0, 0, 0))
pp.set_editor_property("unbound", True)
s = pp.get_editor_property("settings")
s.set_editor_property("override_auto_exposure_method", True)
s.set_editor_property("auto_exposure_method", unreal.AutoExposureMethod.AEM_HISTOGRAM)
s.set_editor_property("override_auto_exposure_bias", True)
s.set_editor_property("auto_exposure_bias", 0.6)
s.set_editor_property("override_auto_exposure_min_brightness", True)
s.set_editor_property("auto_exposure_min_brightness", 0.5)
s.set_editor_property("override_auto_exposure_max_brightness", True)
s.set_editor_property("auto_exposure_max_brightness", 20.0)
pp.set_editor_property("settings", s)
cam = spawn(unreal.CameraActor, (30, -160, 130), (0, 0, 90))
cam.set_actor_label("ShotCam")
cam.set_editor_property("auto_activate_for_player", unreal.AutoReceiveInput.PLAYER0)
spawn(unreal.PlayerStart, (-500, 0, 100))
els.save_current_level()
L("KAT studio map saved")
