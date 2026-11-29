# HERO weapons: offscreen viewmodel stills on the SHADOW build (correct capture: BRLookDevLibrary.capture_view_ex mode 1).
#   ue_scripts/hero/shadow.sh py ue_scripts/hero/vm_hero.py 2400 "-dpcvars=br.vm.Hero=1"
# cfg: ue_scripts/hero/vm_cfg.json {"tag": "after", "tods": ["Golden", "Noon"], "spots": {"shed": [x,y,z], "open": [...]},
#      "shots": [[gun, ads, vfov, view, spot], ...], "frames": 48, "res": [1600, 900]}
# view: "fp" first person | "insp" close 3/4 from the right | "inspl" from the left | "top" above the action | "muzzle"
import json, math, os, unreal
L = unreal.log
V = unreal.Vector
R = unreal.Rotator
T = unreal.BRWeaponTestLibrary
HERE = "C:/Users/confido_employee/ue_scripts/hero"
cfg = json.load(open(HERE + "/" + os.environ.get("HERO_VMCFG", "vm_cfg.json")))
OUT = cfg.get("out", "C:/Users/confido_employee/ue_shots/hero")
FR = int(cfg.get("frames", 48))
RES = cfg.get("res", [1600, 900])
TAG = cfg.get("tag", "v")
os.makedirs(OUT, exist_ok=True)
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
for c in ("r.TextureStreaming 0", "r.Streaming.FullyLoadUsedTextures 1", "r.Nanite.Streaming.ForceLoad 1" ):
    unreal.SystemLibrary.execute_console_command(world, c)
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
TOD = None
if hasattr(unreal, "BRTimeOfDay"):
    TOD = eas.spawn_actor_from_class(unreal.BRTimeOfDay, V(0, 0, 600), R(0, 0, 0))
    TOD.set_editor_property("look_dev", True)
    TOD.bind_targets()
SPOTS = {k: V(*v) for k, v in cfg.get("spots", {"shed": [-120.0, 0.0, 162.0]}).items()}
cam_rot = R(pitch=-1.0, yaw=0.0, roll=0.0)


def hfov(v):
    return math.degrees(2 * math.atan(math.tan(math.radians(v) / 2) * RES[0] / RES[1]))


VIEWS = cfg.get("views", {
    "insp": [[-8.0, 38.0, 14.0], [45.0, 12.0, -22.0]],
    "inspl": [[-6.0, -40.0, 12.0], [45.0, 8.0, -22.0]],
    "top": [[-30.0, 18.0, 34.0], [40.0, 10.0, -14.0]],
    "muzzle": [[30.0, 30.0, 10.0], [85.0, 10.0, -20.0]],
})
# gun-alone close-ups: (camera direction from target, distance cm, target along the gun axis (-1 rear .. +1 front), dz cm)
GV = {"act": ((-0.45, 1.0, 0.35), 34.0, -0.25, 2.0), "actl": ((-0.45, -1.0, 0.35), 34.0, -0.25, 2.0),
      "front": ((0.25, 1.0, 0.3), 40.0, 0.55, 0.0), "rear": ((-1.0, 0.55, 0.55), 30.0, -0.35, 6.0),
      "whole": ((0.0, 1.0, 0.12), 95.0, 0.0, 0.0)}
GV.update({k: tuple(v) for k, v in cfg.get("gv", {}).items()})
for tod in cfg.get("tods", ["Golden"]):
    if TOD:
        i = TOD.find_preset(tod)
        TOD.set_preset(i, True)
        L("HEROVM tod %s -> preset %d" % (tod, i))
    for row in cfg["shots"]:
        gid, ads, vf, view, spot = row[:5]
        eye = SPOTS[spot]
        T.fx_clear(world)
        gunview = view in GV
        a = T.spawn_viewmodel_preview_ex(world, gid, eye, cam_rot, ads, -1.0, not gunview, -1.0, -1.0, False)
        if gunview:
            # close-up of the gun alone (no arms): frame relative to the bounds of the viewmodel part meshes
            lo = None; hi = None
            for c in a.get_components_by_class(unreal.StaticMeshComponent):
                if not c.get_name().startswith("VM_"):
                    continue
                o, e, _r = unreal.SystemLibrary.get_component_bounds(c)
                mn = V(o.x - e.x, o.y - e.y, o.z - e.z); mx = V(o.x + e.x, o.y + e.y, o.z + e.z)
                lo = mn if lo is None else V(min(lo.x, mn.x), min(lo.y, mn.y), min(lo.z, mn.z))
                hi = mx if hi is None else V(max(hi.x, mx.x), max(hi.y, mx.y), max(hi.z, mx.z))
            cen = V((lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2)
            half = (hi.x - lo.x) / 2
            dirv, dist, frac, dz = GV[view]
            fr = cfg.get("gv_frac", {}).get(gid, {}).get(view, frac)
            if view == "whole":
                dist = half / math.tan(math.radians(vf) / 2) * 1.12
            tgt = V(cen.x + fr * half, cen.y, cen.z + dz)
            d = V(*dirv); n = math.sqrt(d.x * d.x + d.y * d.y + d.z * d.z)
            loc = V(tgt.x + d.x / n * dist, tgt.y + d.y / n * dist, tgt.z + d.z / n * dist)
            rot = T.aim_at(loc, tgt)
            fov = vf
        elif view == "fp":
            loc, rot, fov = eye, cam_rot, hfov(vf)
        else:
            d, tg = VIEWS[view]
            tgo = cfg.get("insp_t", {}).get(gid)
            if tgo and view.startswith("insp"):
                tg = tgo
            tgt = eye + V(*tg)
            loc = tgt + V(*d)
            rot = T.aim_at(loc, tgt)
            fov = vf
        path = "%s/%s_%s_%s_%s_%s%s.png" % (OUT, TAG, gid, view, spot, tod.lower(), "_ads" if ads > 0.9 else "")
        ok = unreal.BRLookDevLibrary.capture_view_ex(world, loc, rot, fov, RES[0], RES[1], FR, path, 1)
        L("HEROVM %s ok=%s" % (path, ok))
        if a:
            a.destroy_actor()
L("HEROVM DONE")
