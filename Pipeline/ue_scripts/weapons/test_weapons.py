# Headless checks of the weapons C++ (needs the rebuilt module: run on the shadow project or after ue-build):
#   ue_scripts/weapons/shadow_py.sh  ue_scripts/weapons/test_weapons.py      (or ue-py-gpu ... once the real module is built)
# 1) target binding, 2) zeroed test shots at the range targets (with an elevation correction pass),
# 3) steel swing, 4) viewmodel stills hip / ADS / firing -> C:/Users/confido_employee/ue_shots/weapons/vm_*.png
import json, math, os, unreal
L = unreal.log
V = unreal.Vector
R = unreal.Rotator
T = unreal.BRWeaponTestLibrary
cap = unreal.RangeTerrainEditorLibrary
OUT = "C:/Users/confido_employee/ue_shots/weapons"
HERE = "C:/Users/confido_employee/ue_scripts/weapons"
cfg = json.load(open(HERE + "/test_cfg.json")) if os.path.exists(HERE + "/test_cfg.json") else {}
STEPS = cfg.get("steps", ["targets", "shots", "swing", "vm"])
FRAMES = int(cfg.get("frames", 24))
RES = cfg.get("res", [1280, 720])

unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
unreal.SystemLibrary.execute_console_command(world, "r.TextureStreaming 0")
os.makedirs(OUT, exist_ok=True)
EYE = V(-120.0, 0.0, 162.0)

if "targets" in STEPS:
    for line in T.describe_targets(world).splitlines():
        L("BRWTEST target %s" % line)

TGT = {   # id -> UE centre (BRRangeTargets.cpp table)
    "steel-7": V(700.00, -298.46, 135.00), "paper-25": V(2500.00, -368.22, 140.00), "steel-25": V(2500.00, -580.84, 135.00),
    "steel-100": V(10000.00, -530.37, 102.50), "paper-100": V(10000.00, -176.65, 150.00), "steel-200": V(20000.00, 1160.11, 102.50),
    "steel-300": V(30000.00, 2794.15, 112.55), "steel-500": V(50000.00, 3768.54, 117.50), "steel-1000": V(100000.00, 8407.31, 155.00),
}
if "shots" in STEPS:
    import re
    plan = cfg.get("shots", [("p17", "steel-7"), ("p17", "paper-25"), ("m700", "paper-100"), ("m700", "steel-100"), ("m700", "steel-300"),
                             ("m700", "steel-500"), ("ar15", "steel-200"), ("m82", "steel-1000")])
    for gid, tid in plan:
        aim = T.aim_at(EYE, TGT[tid])
        rng = (TGT[tid].x - EYE.x) / 100.0
        elev = T.dope_mrad(world, gid, rng) if rng > 150 else 0.0   # dial the solver's dope like a shooter would
        for k in range(2):
            card = T.test_shot(world, gid, EYE, aim, True, elev)
            L("BRWTEST shot %s -> %s pass %d elev %+.2f: %s" % (gid, tid, k, elev, card))
            if "HIT" in card.split("|")[1]:
                break
            m = re.search(r"LOS ([+-][0-9.]+) / ([+-][0-9.]+) mrad", card)
            if not m:
                break
            elev -= float(m.group(1)) * 0.5   # crude correction (miss angle measured at the impact range)
    # wind on (4 m/s from the right): drift check at 300 m
    card = T.test_shot(world, "m700", EYE, T.aim_at(EYE, TGT["steel-300"]), False, 0.0)
    L("BRWTEST windshot m700 -> steel-300 (wind on): %s" % card)

if "swing" in STEPS:
    L("BRWTEST swing %s" % T.poke_target(world, 0, 1700.0, 0.0078, 0.5))
    L("BRWTEST swing %s" % T.poke_target(world, 4, 3300.0, 0.0078, 1.5))

if "vm" in STEPS:
    cam_rot = R(pitch=-1.0, yaw=0.0, roll=0.0)

    def hfov(v):
        return math.degrees(2 * math.atan(math.tan(math.radians(v) / 2) * 16.0 / 9.0))
    for gid, ads, vf, fire in cfg.get("vm", [("p17", 0.0, 50.0, -1), ("p17", 1.0, 52.0, -1), ("p17", 0.0, 50.0, 0.03),
                                             ("m700", 0.0, 44.0, -1), ("m700", 0.0, 44.0, 0.33), ("m700", 0.6, 40.0, -1),
                                             ("ar15", 0.0, 46.0, -1), ("m82", 0.0, 50.0, -1)]):
        a = T.spawn_viewmodel_preview(world, gid, EYE, cam_rot, ads, fire)
        tag = "%s_%s%s" % (gid, "ads" if ads > 0.9 else ("hip" if ads < 0.1 else "ads%02d" % int(ads * 100)), "_fire" if fire >= 0 else "")
        ok = cap.capture_view(world, EYE, cam_rot, hfov(vf), RES[0], RES[1], FRAMES, "%s/vm_%s.png" % (OUT, tag))
        L("BRWTEST vm %s ok=%s actor=%s" % (tag, ok, a))
        if a:
            a.destroy_actor()
L("BRWTEST DONE")
