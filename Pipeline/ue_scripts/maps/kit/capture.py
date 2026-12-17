# W14 KIT (ue-py-gpu): offscreen stills of a level (BRLookDevLibrary.capture_view_ex mode 1).
# Args: ue_scripts/maps/kit/_cap.json {"level": "/Game/...", "out": "C:/.../shots", "res": [w, h], "frames": n,
#   "sun": [pitch, yaw] | null, "night": false, "views": [{"name", "eye": [x,y,z] m, "tgt": [x,y,z] m, "vfov": deg}]}
import json, math, os, sys, time
import unreal
HERE = "C:/Users/confido_employee/ue_scripts/maps/kit"
cfg = json.load(open(HERE + "/_cap.json"))
L = unreal.log
V = unreal.Vector
unreal.EditorLoadingAndSavingUtils.load_map(cfg["level"])
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
actors = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor)
W_, H_ = cfg.get("res", [1600, 900])
FR = int(cfg.get("frames", 32))
OUT = cfg.get("out", "C:/Users/confido_employee/ue_shots/kit")
os.makedirs(OUT, exist_ok=True)
for cv in ["r.TextureStreaming 0"] + cfg.get("cvars", []):
    unreal.SystemLibrary.execute_console_command(world, cv)
sun = None
for a in actors:
    if isinstance(a, unreal.DirectionalLight):
        sun = a


def run_pass(pc):
    if sun is not None and pc.get("sun"):
        p, y = pc["sun"]
        sun.set_actor_rotation(unreal.Rotator(0, p, y), False)
    if sun is not None and pc.get("sun_intensity") is not None:
        sun.get_component_by_class(unreal.DirectionalLightComponent).set_intensity(float(pc["sun_intensity"]))
    if pc.get("mpc"):
        mpc_ = unreal.EditorAssetLibrary.load_asset("/Game/BRMaps/Materials/MPC_Kit")
        lib = getattr(unreal, "MaterialLibrary", None) or getattr(unreal, "KismetMaterialLibrary", None)
        for k, v in pc["mpc"].items():
            try:
                lib.set_scalar_parameter_value(world, mpc_, k, float(v))
            except Exception as ex:
                L("KITCAP MPC runtime set failed (%s): editing the asset default (not saved)" % ex)
                sp = list(mpc_.get_editor_property("scalar_parameters"))
                for q in sp:
                    if str(q.get_editor_property("parameter_name")) == k:
                        q.set_editor_property("default_value", float(v))
                mpc_.set_editor_property("scalar_parameters", sp)
            L("KITCAP MPC %s = %s" % (k, v))
    for a in actors:
        if pc.get("sky_intensity") is not None and isinstance(a, unreal.SkyLight):
            a.get_component_by_class(unreal.SkyLightComponent).set_intensity(float(pc["sky_intensity"]))
        if pc.get("fog_density") is not None and isinstance(a, unreal.ExponentialHeightFog):
            a.get_component_by_class(unreal.ExponentialHeightFogComponent).set_fog_density(float(pc["fog_density"]))
    if pc.get("exposure") is not None:      # manual exposure (night passes: auto exposure would lift the night to day)
        for a in actors:
            if isinstance(a, unreal.PostProcessVolume):
                st = a.get_editor_property("settings")
                for k, v in (("auto_exposure_method", unreal.AutoExposureMethod.AEM_MANUAL), ("auto_exposure_bias", float(pc["exposure"])),
                             ("auto_exposure_apply_physical_camera_exposure", False)):
                    try:
                        st.set_editor_property("override_" + k, True)
                        st.set_editor_property(k, v)
                    except Exception as ex:
                        L("KITCAP ppv %s: %s" % (k, ex))
                a.set_editor_property("settings", st)
                L("KITCAP manual exposure bias %s" % pc["exposure"])
    for cv in pc.get("pass_cvars", []):
        unreal.SystemLibrary.execute_console_command(world, cv)
    try:
        unreal.RangeTerrainEditorLibrary.finish_all_compilation()
    except Exception as ex:
        L("KITCAP finish_all_compilation n/a: %s" % ex)
    for v in pc["views"]:
        e = V(*[c * 100.0 for c in v["eye"]]); t = V(*[c * 100.0 for c in v["tgt"]])
        rot = unreal.MathLibrary.make_rot_from_x(t - e)
        vf = v.get("vfov", 50.0)
        hfov = math.degrees(2 * math.atan(math.tan(math.radians(vf) / 2) * W_ / H_))
        t0 = time.time()
        path = "%s/%s.png" % (OUT, v["name"])
        ok = unreal.BRLookDevLibrary.capture_view_ex(world, e, rot, hfov, W_, H_, FR, path, 1)
        L("KITCAP %s ok=%s %.1fs" % (path, ok, time.time() - t0))


for pc in cfg.get("passes", [cfg]):
    run_pass(pc)
L("KITCAP DONE")
