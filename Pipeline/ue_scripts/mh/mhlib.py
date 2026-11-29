# W9 MHGEN helpers shared by the MHGen scripts (run inside the MHGen editor / commandlet).
import json, os, time, traceback
import unreal

MH_DIR = r"C:\Users\confido_employee\ue_scripts\mh"
OUT_DIR = os.path.join(MH_DIR, "out")
os.makedirs(OUT_DIR, exist_ok=True)

_T0 = time.time()
_STEP = {"name": None, "t": _T0}
_RESULT_PATH = [None]


def set_result_file(name):
    _RESULT_PATH[0] = os.path.join(OUT_DIR, name)
    with open(_RESULT_PATH[0], "w") as f:
        f.write("")


def note(msg, **kv):
    line = "%.1f %s" % (time.time() - _T0, msg)
    if kv:
        line += " " + json.dumps(kv, default=str)
    unreal.log("BRMH " + line)
    if _RESULT_PATH[0]:
        with open(_RESULT_PATH[0], "a") as f:
            f.write(line + "\n")


def step(name):
    """Start a timed step (logs the previous step's duration)."""
    now = time.time()
    if _STEP["name"]:
        note("STEP-END %s %.1fs" % (_STEP["name"], now - _STEP["t"]))
    _STEP["name"] = name
    _STEP["t"] = now
    if name:
        note("STEP %s" % name)


def guard(fn, *a, **k):
    try:
        return fn(*a, **k)
    except Exception as e:
        note("EXCEPTION %r\n%s" % (e, traceback.format_exc()))
        return None


def sub():
    return unreal.get_editor_subsystem(unreal.MetaHumanCharacterEditorSubsystem)


def create_character(package_path, name, overwrite=True):
    eal = unreal.EditorAssetLibrary
    full = package_path + "/" + name
    if eal.does_asset_exist(full):
        if overwrite:
            eal.delete_asset(full)
        else:
            return unreal.load_asset(full)
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    return tools.create_asset(asset_name=name, package_path=package_path, asset_class=unreal.MetaHumanCharacter,
                              factory=unreal.new_object(type=unreal.MetaHumanCharacterFactoryNew))


def vec_list(arr):
    return [[float(v.x), float(v.y), float(v.z)] for v in arr]


def bbox(arr):
    xs = [v.x for v in arr]; ys = [v.y for v in arr]; zs = [v.z for v in arr]
    return [[min(xs), min(ys), min(zs)], [max(xs), max(ys), max(zs)]]


def dump_json(name, obj):
    p = os.path.join(OUT_DIR, name)
    with open(p, "w") as f:
        json.dump(obj, f, indent=1, default=str)
    return p


# ---- tick-driven jobs (full editor): async work (texture synthesis futures, texture compiles) completes between ticks ----
_TICK = {"gen": None, "handle": None, "wait_until": 0.0, "t0": 0.0, "timeout": 3600.0}


def run_ticked(gen_fn, timeout_s=3600.0, quit_at_end=True):
    """Run generator gen_fn() one step per editor tick. A step may `yield seconds` to let the engine tick that long.
    In a commandlet (no slate ticks) the generator is simply iterated with time.sleep-free waits."""
    import unreal as _u
    _TICK["gen"] = gen_fn(); _TICK["t0"] = time.time(); _TICK["timeout"] = timeout_s
    if _u.SystemLibrary.is_unattended() and not hasattr(_u, "register_slate_post_tick_callback"):
        for _ in _TICK["gen"]:
            pass
        return

    def _tick(dt):
        now = time.time()
        if now < _TICK["wait_until"] or _TICK.get("busy"):
            return  # re-entrant ticks (a blocking call inside a step pumps slate) are skipped
        done = False
        _TICK["busy"] = True
        try:
            r = next(_TICK["gen"])
            if isinstance(r, (int, float)):
                _TICK["wait_until"] = now + float(r)
        except StopIteration:
            done = True
        except Exception as e:
            note("EXCEPTION in ticked job %r\n%s" % (e, traceback.format_exc()))
            done = True
        finally:
            _TICK["busy"] = False
        if now - _TICK["t0"] > _TICK["timeout"]:
            note("TIMEOUT ticked job")
            done = True
        if done:
            _u.unregister_slate_post_tick_callback(_TICK["handle"])
            note("ticked job finished")
            if quit_at_end:
                _u.SystemLibrary.quit_editor()
    _TICK["handle"] = _u.register_slate_post_tick_callback(_tick)
