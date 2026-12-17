# W14 ACADEMY: print the phase-2 coordinate sheet (world metres, UE axes; R0 = origin, posts face +X; bearing = degrees from +X
# towards +Y; z = ground from the landscape data). Reads layout.py + data/report_*.json (written by the UE builders).
#   python3 report_phase2.py
import json, math, os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, HERE + "/ue")
import layout as LY


def gz(x, y):
    try:
        import groundlib
        if not hasattr(gz, "G"):
            gz.G = groundlib.Ground()
        return float(gz.G.z(x, y))
    except Exception:
        return float("nan")


def db(x, y):
    return "%7.1f m  brg %6.2f" % (math.hypot(x, y), math.degrees(math.atan2(y, x)))


def rd(n):
    p = HERE + "/data/" + n
    return json.load(open(p)) if os.path.exists(p) else {}


S = rd("report_structures.json")
C = rd("report_campus.json")
print("POSTS (PlayerStart BRPost_<id>, facing +X; R0 also tag Bench)")
for k, (x, y) in LY.POSTS.items():
    print("  %-3s (%8.2f, %8.2f) ground %.2f%s" % (k, x, y, gz(x, y), "  (on the shed slab, +0.10)" if k == "R0" else ""))
print("RIFLE SHED firing points (x, y, slab z): " + ", ".join("%s (%.1f, %.1f)" % (k, v[0], v[1]) for k, v in S.get("shed_points", {}).items()))
print("KD LANE (plate stand = footing top; number board on the berm crest %.1f m behind, %.1f m left of the plate line)" % (LY.KD_BERM["dx"], -LY.KD_BOARD_DY))
for d in LY.KD_DIST:
    x, y = LY.KD["kd%d" % d]
    bx = d + LY.KD_BERM["dx"]; by = LY.KD_Y * bx / d + LY.KD_BOARD_DY
    print("  KD %3d  stand (%7.2f, %6.2f) z %.2f  %s   board (%7.2f, %6.2f) z %.2f" % (d, x, y, gz(x, y), db(x, y), bx, by, gz(bx, by)))
print("UKD plate stands (footings)")
for k, (x, y) in list(LY.UKD.items()) + list(LY.GLINT.items()):
    print("  %-3s (%7.2f, %7.2f) z %6.2f  %s" % (k, x, y, gz(x, y), db(x, y)))
print("UKD landmarks")
for k, v in LY.LANDMARKS.items():
    x, y = v["c"]
    print("  %-14s (%7.2f, %7.2f) z %6.2f  %s" % (k, x, y, gz(x, y), db(x, y)))
print("  fence line %s (corner post at %s)" % (LY.FENCE_UKD, LY.FENCE_UKD[1]))
print("PISTOL (P1 %s): bays centre y %s; lanes y = bay + %s; carrier rails x %.1f..%.1f, turning frames x %.1f; impact berm toe x %.1f crest x %.1f h %.1f"
      % (LY.POSTS["P1"], [LY.POSTS["P1"][1] + b for b in LY.BAY_Y], LY.LANE_Y, LY.POSTS["P1"][0] + LY.BAY["rail_x0"], LY.POSTS["P1"][0] + LY.BAY["rail_x0"] + 24,
         LY.POSTS["P1"][0] + LY.BAY["frame_x"], LY.POSTS["P1"][0] + LY.BAY["impact_toe"], LY.POSTS["P1"][0] + LY.BAY["impact_crest"], LY.BAY["impact_h"]))
pi = S.get("pistol", {})
print("  booth %s  Mendel's wall %s  ammo bunker %s" % (pi.get("booth"), pi.get("mendels_wall"), pi.get("ammo_bunker")))
print("P5 / PAD: pad x %.0f..%.0f y %.0f..%.0f; skid circle %s r %s; cover cars %s (middle = red); car-park berm %s; car park %s; Hollis car %s"
      % (LY.PAD["x0"], LY.PAD["x1"], LY.PAD["y0"], LY.PAD["y1"], LY.SKID["c"], LY.SKID["r"], LY.COVER_CARS, LY.CARPARK_BERM, LY.CARPARK, LY.HOLLIS_CAR))
print("  armoury origin %s yaw %s (front x = %.1f), P5 canopy %s; floodlight masts %s; fuel canopy %s; instructor hut %s; carport %s"
      % (LY.ARMOURY["origin"], LY.ARMOURY["yaw"], LY.ARMOURY["origin"][0], LY.CANOPY, LY.FLOODLIGHTS, LY.FUEL["c"], LY.HUT["c"], LY.CARPORT))
print("  village street y %.0f..%.0f, facades x %s (+%.1f m wide each, N side front y %.0f, S side front y %.0f)"
      % (LY.VILLAGE["street_y0"], LY.VILLAGE["street_y1"], LY.VILLAGE["xs"], LY.VILLAGE["bays"] * LY.VILLAGE["bay_w"], LY.VILLAGE["street_y1"], LY.VILLAGE["street_y0"]))
print("CORRIDORS (3 m wide, flat, clear):")
for k, v in LY.CORRIDORS.items():
    print("  %-8s %s" % (k, v))
for k, v in C.get("buildings", {}).items():
    fp = v.get("info", {}).get("footprint")
    if fp:
        print("  building %-12s footprint %s" % (k, [[round(c[0], 1), round(c[1], 1)] for c in fp]))
