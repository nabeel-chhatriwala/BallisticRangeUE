# Offscreen FX stills (shadow project): impacts by surface + brass, captured with the terrain capture helper.
#   ue_scripts/weapons/shadow_py.sh ue_scripts/weapons2/fx_stills.py
import json, os, unreal
L = unreal.log
V = unreal.Vector
T = unreal.BRWeaponTestLibrary
cap = unreal.RangeTerrainEditorLibrary
OUT = "C:/Users/confido_employee/ue_shots/weapons2"
cfg = json.load(open("C:/Users/confido_employee/ue_scripts/weapons2/fx_cfg.json"))
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
unreal.SystemLibrary.execute_console_command(world, "r.TextureStreaming 0")


def ground(x, y):
    h = unreal.SystemLibrary.line_trace_single(world, V(x, y, 3000), V(x, y, -3000), unreal.TraceTypeQuery.TRACE_TYPE_QUERY1, True, [],
                                               unreal.DrawDebugTrace.NONE, True)
    return h.to_tuple()[4] if h else V(x, y, 100)


for job in cfg["jobs"]:
    T.fx_clear(world)
    kind = job["kind"]
    if kind == "impact":
        p = V(*job["pos"])
        if job.get("ground"):
            p = ground(p.x, p.y)
        r = T.test_impact(world, job["surface"], p, V(*job.get("normal", [0, 0, 1])), V(1, 0, -0.05), job.get("dist", 20.0), job.get("energy", 1700.0), job["t"])
    else:
        r = T.test_brass(world, job["gun"], V(*job["pos"]), V(*job["vel"]), job.get("n", 6), job["t"])
    cam = V(*job["cam"])
    tgt = V(*job["look"]) if "look" in job else p
    ok = cap.capture_view(world, cam, T.aim_at(cam, tgt), job.get("fov", 50.0), 1280, 720, 6, "%s/%s.png" % (OUT, job["name"]))
    L("BRWFX %s %s ok=%s" % (job["name"], r, ok))
L("BRWFX DONE")
