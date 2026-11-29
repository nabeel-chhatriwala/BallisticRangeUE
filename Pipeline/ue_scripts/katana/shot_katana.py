# run inside a rendered -game session:  -ExecCmds="py C:/.../shot_katana.py"; steps the ShotCam through the stills, takes HighResShots, quits.
import unreal, math, os, time
L = unreal.log
OUT = os.environ.get("KAT_SHOTS", "C:/Users/confido_employee/ue_scripts/katana/shots")
os.makedirs(OUT, exist_ok=True)
SHOTS = [  # name, eye, target, fov
    ("ue_katana_full", (24, -160, 112), (24, 0, 108), 52),
    ("ue_katana_kissaki", (60, -24, 112.8), (66, 0, 120.5), 36),
    ("ue_katana_hamon", (36, -15, 116.3), (36, 0, 121.2), 30),
    ("ue_katana_tsuka", (-2, -34, 126), (-8, 0, 119), 55),
    ("ue_katana_guard", (22, -20, 127), (1, 0, 120), 55),
    ("ue_katana_saya", (30, -80, 100), (14, 0, 98), 45),
    ("ue_katana_blood", (50, -30, 113.5), (56, 0, 120.8), 42),      # BloodAmount 0.75 + Wear 0.5 on a dynamic material instance
]
st = {"f": 0, "i": 0, "cam": None, "phase": 0, "t": 0}
T0 = time.time()
def now(): return time.time() - T0
_W = [None]
def world():
    if _W[0] is None:
        _W[0] = unreal.load_object(None, "/Game/Melee/Katana/L_KatanaStudio.L_KatanaStudio")   # the running map's UWorld (no GEditor world in -game)
        L("KAT shot: world %s" % _W[0])
    return _W[0]
def look(eye, tgt):
    d = unreal.Vector(tgt[0] - eye[0], tgt[1] - eye[1], tgt[2] - eye[2])
    yaw = math.degrees(math.atan2(d.y, d.x)); pitch = math.degrees(math.atan2(d.z, math.hypot(d.x, d.y)))
    return unreal.Rotator(0, pitch, yaw)
def tick(dt):
    st["f"] += 1
    if st["cam"] is None:
        if now() < 3:
            return
        w = world()
        cams = unreal.GameplayStatics.get_all_actors_of_class(w, unreal.CameraActor)
        L("KAT shot: cameras %s world %s" % (cams, w))
        if not cams:
            st["cam"] = False
            return
        st["cam"] = cams[0]
        st["f"] = 0
        st["t"] = now() + 35.0      # first shot after ~38 s: shaders / Lumen / VSM need to finish
        return
    if st["cam"] is False:
        if st["f"] == 3:
            unreal.SystemLibrary.execute_console_command(world(), "quit")
        return
    if st["i"] >= len(SHOTS):
        if now() > st["t"] + 5:
            unreal.SystemLibrary.execute_console_command(world(), "quit")
        return
    name, eye, tgt, fov = SHOTS[st["i"]]
    if name == "ue_katana_blood" and st["phase"] == 0:
        for a in unreal.GameplayStatics.get_all_actors_of_class(world(), unreal.StaticMeshActor):
            if a.get_actor_label() == "Katana":
                mid = a.static_mesh_component.create_dynamic_material_instance(0)
                mid.set_scalar_parameter_value("BloodAmount", 0.75)
                mid.set_scalar_parameter_value("Wear", 0.5)
                L("KAT shot: dynamic MI %s" % mid)
    if st["phase"] == 0:
        st["cam"].set_actor_location_and_rotation(unreal.Vector(*eye), look(eye, tgt), False, False)
        st["cam"].get_component_by_class(unreal.CameraComponent).set_editor_property("field_of_view", float(fov))
        st["phase"] = 1; st["t"] = max(st["t"], now()) if st["i"] == 0 else now()
    elif st["phase"] == 1 and now() - st["t"] > 7.0:     # let TSR / Lumen / VSM settle
        unreal.SystemLibrary.execute_console_command(world(), 'HighResShot 1600x900 filename="%s/%s.png"' % (OUT, name))
        L("KAT shot: %s requested" % name)
        st["phase"] = 2; st["t"] = now()
    elif st["phase"] == 2 and now() - st["t"] > 5.0:
        st["i"] += 1; st["phase"] = 0; st["t"] = now()
unreal.register_slate_post_tick_callback(tick)
L("KAT shot: tick registered")
