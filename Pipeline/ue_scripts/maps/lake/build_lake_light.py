# W14 LAKE step (ue-py): the lighting preset sublevel Lake_Light_afternoon (sun 215 / 30 post frame, sky, cumulus, haze,
# unbound post). Every look value lives in light_cfg.json (re-run to apply). Assets: /Game/BRMaps/Lake/Lighting/*.
# The persistent level holds no lights; CORE's UBRMapSubsystem streams this sublevel before the first level flush.
import json, sys, time
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/lake")
import importlib, lakelib
importlib.reload(lakelib)
from lakelib import *

eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
CFG = json.load(open(HERE + "/light_cfg.json"))
LDIR = LAKE + "/Lighting"
ensure_dir(LDIR)
KEEP = ('WorldSettings', 'Brush', 'DefaultPhysicsVolume', 'LevelBounds', 'GameplayDebuggerPlayerManager', 'AbstractNavData')


def lc(c):
    return unreal.LinearColor(*(list(c) + [1.0] * (4 - len(c))))


def cloud_mi(name, coverage, density):
    path = LDIR + "/" + name
    parent = unreal.load_asset("/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst")
    if not parent:
        L("LAKEL no engine cloud material"); return None
    mi = unreal.load_asset(path) if eal.does_asset_exist(path) else \
        AT.create_asset(name, LDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    names = ("Cloud_GlobalCoverage", "Cloud_GlobalDensity")
    vals = []
    for p, v in zip(names, (coverage, density)):
        if not MEL.set_material_instance_scalar_parameter_value(mi, p, v):
            # the engine cloud MI reports these as global parameters the setter does not resolve: write the override list
            pi = unreal.MaterialParameterInfo()
            pi.set_editor_property("name", p)
            pi.set_editor_property("association", unreal.MaterialParameterAssociation.GLOBAL_PARAMETER)
            pi.set_editor_property("index", -1)
            sv = unreal.ScalarParameterValue()
            sv.set_editor_property("parameter_info", pi); sv.set_editor_property("parameter_value", v)
            vals.append(sv)
    if vals:
        cur = [x for x in mi.get_editor_property("scalar_parameter_values")
               if str(x.get_editor_property("parameter_info").get_editor_property("name")) not in names]
        mi.set_editor_property("scalar_parameter_values", cur + vals)
        MEL.update_material_instance(mi)
    for p in names:
        L("LAKEL cloud %s %s now %s" % (name, p, MEL.get_material_instance_scalar_parameter_value(mi, p)))
    save(mi)
    return mi


def spawn(cls, x, y, z, rot=(0, 0, 0), label="", folder="Lighting"):
    a = eas.spawn_actor_from_class(cls, V(x * 100.0, y * 100.0, z * 100.0), R(*rot))
    a.set_actor_label(label)
    a.set_folder_path(folder)
    return a


def setp(obj, d):
    for k, v in d.items():
        if k.startswith("_"):
            continue
        cur = obj.get_editor_property(k)
        if isinstance(cur, unreal.LinearColor):
            v = lc(v)
        elif isinstance(cur, unreal.Color):
            v = unreal.Color(int(v[0]), int(v[1]), int(v[2]), int(v[3]) if len(v) > 3 else 255)
        elif isinstance(cur, unreal.Vector):
            v = V(*v)
        elif isinstance(v, str) and "." in v:
            mod, enum = v.split(".", 1)
            v = getattr(getattr(unreal, mod), enum)
        obj.set_editor_property(k, v)


def sun_rot(bearing, elev):
    """Rotator (roll, pitch, yaw) of a directional light whose SOURCE is at (bearing, elevation) in the post frame
    (bearing 0 = +X = toward the stage, 90 = +Y)."""
    return (0.0, -elev, bearing + 180.0)


def build(c):
    s = c["sun"]
    sun = spawn(unreal.DirectionalLight, 0, 0, 60, sun_rot(s["bearing"], s["elevation"]), c["sun_label"])
    sc = sun.light_component
    sc.set_mobility(unreal.ComponentMobility.MOVABLE)
    sc.set_editor_property("atmosphere_sun_light", True)
    setp(sc, s["props"])
    atmo = spawn(unreal.SkyAtmosphere, 0, 0, 0, label="SkyAtmosphere")
    ac = atmo.get_component_by_class(unreal.SkyAtmosphereComponent)
    ac.set_editor_property("transform_mode", unreal.SkyAtmosphereTransformMode.PLANET_TOP_AT_ABSOLUTE_WORLD_ORIGIN)
    setp(ac, c["atmo"])
    sky = spawn(unreal.SkyLight, 0, 0, 20, label="SkyLight")
    skc = sky.light_component
    skc.set_mobility(unreal.ComponentMobility.MOVABLE)
    skc.set_editor_property("real_time_capture", True)
    skc.set_editor_property("source_type", unreal.SkyLightSourceType.SLS_CAPTURED_SCENE)
    setp(skc, c["skylight"])
    cloud = spawn(unreal.VolumetricCloud, 0, 0, 0, label="VolumetricCloud")
    cc = cloud.get_component_by_class(unreal.VolumetricCloudComponent)
    cm_ = cloud_mi("MI_Lake_Cloud_" + c["name"], c["cloud"]["coverage"], c["cloud"]["density"])
    if cm_:
        cc.set_editor_property("material", cm_)
    setp(cc, c["cloud"].get("props", {}))
    fog = spawn(unreal.ExponentialHeightFog, 0, 0, c["fog"].get("_z", 0.0) / 100.0, label="HeightFog")
    fc = fog.component
    setp(fc, c["fog"])
    sec = c["fog"].get("_second")
    if sec:
        try:
            sd = fc.get_editor_property("second_fog_data")
            for k, v in sec.items():
                sd.set_editor_property(k, v)
            fc.set_editor_property("second_fog_data", sd)
        except Exception as ex:
            L("LAKEL second fog: %s" % ex)
    ppv = spawn(unreal.PostProcessVolume, 0, 0, 0, label="PostProcess_" + c["name"])
    ppv.set_editor_property("unbound", True)
    ppv.set_editor_property("priority", 0.0)
    st = ppv.get_editor_property("settings")
    for k, v in c["post"].items():
        cur = st.get_editor_property(k)
        if isinstance(cur, unreal.Vector4):
            v = unreal.Vector4(*v)
        elif isinstance(cur, unreal.LinearColor):
            v = lc(v)
        elif isinstance(v, str) and v.startswith("/"):
            v = unreal.load_asset(v)
        elif isinstance(v, str):
            mod, enum = v.split(".", 1); v = getattr(getattr(unreal, mod), enum)
        st.set_editor_property("override_" + k, True)
        st.set_editor_property(k, v)
    ppv.set_editor_property("settings", st)
    L("LAKEL %s: sun rot %s" % (c["name"], sun.get_actor_rotation()))


for name in [k for k in CFG if not k.startswith("_")]:
    path = MAPS + "/Lake_Light_" + name
    assert unreal.EditorLoadingAndSavingUtils.load_map(path), path
    w = ues.get_editor_world()
    for a in unreal.GameplayStatics.get_all_actors_of_class(w, unreal.Actor):
        if a.get_class().get_name() not in KEEP:
            eas.destroy_actor(a)
    c = CFG[name]; c["name"] = name
    build(c)
    for i in range(10):
        if unreal.EditorLoadingAndSavingUtils.save_map(w, path):
            L("LAKEL saved %s" % path); break
        time.sleep(5)
    else:
        raise RuntimeError("save failed " + path)
L("LAKE_LIGHT_DONE")
