# W14 LAKE: writes tests/cap_evidence.txt (br-test --render --script) from layout.py / the terrain heights.
#   ~/ai-video/venv/bin/python -I tests/make_evidence.py [perf=1] [scope=1] [wide=1] [dest=1]
# Scope stills: br.boom.Cam from the L0 eye with the m700 scope_5_25 true field (4.4 deg at 5x, FOV ~ 1/mag) spread over the
# frame height (camera horizontal fov = true fov * 16/9): 5x 7.8, 6x 6.5, 25x 1.56 deg. Naked eye: fov 70.
# Stand-ins (br.Spawn human_m02, snapped to the ground) at the photographer, groundskeeper and rifleman spots.
import math, os, sys
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, HERE)
import layout as Lo
import structs as St

ARGS = dict(a.split("=") for a in sys.argv[1:])
ON = lambda k: ARGS.get(k, "1") == "1"
EYE = (1.2, 0.0, Lo.POST[2] + 1.65)   # 1.2 m ahead of the post: the player's first-person arms stay behind the test camera
ASPECT = 16.0 / 9.0
TRUE5 = 4.4


def fov_mag(m):
    return round(TRUE5 * 5.0 / m * ASPECT, 2)


def cm(*p):
    return " ".join("%d" % round(v * 100.0) for v in p)


def cam(eye, at, fov):
    return "br.boom.Cam %s %s %s" % (cm(*eye), cm(*at), fov)


def gz(x, y):
    return St.gz(x, y)


t = [3.0]
L = []


def at(dt, cmd):
    t[0] += dt
    L.append("%.1f %s" % (t[0], cmd))


def shot(name, settle=3.5):
    at(settle, "br.perf.Shot @OUT@/%s.png" % name)


L.append("# W14 LAKE evidence (--render, Campaign_Lake, afternoon). World cm; L0 eye %s" % cm(*EYE))
at(0, "br.map.Info")
at(1, "br.perf.log 1")
at(1, "br.map.Light afternoon")
at(1, "br.map.Post L0")
spots = {"photog": (Lo.PHOTOGRAPHER, 192), "grounds": (Lo.GROUNDSKEEPER, 194), "rifle": (Lo.RIFLEMAN, 197)}
for k, ((x, y), yaw) in spots.items():
    at(0.5, "br.Spawn human_m02 at=%s yaw=%d" % (cm(x, y, gz(x, y) + 1.0).replace(" ", ","), yaw))
far = (Lo.GROUNDSKEEPER[0], Lo.GROUNDSKEEPER[1], gz(*Lo.GROUNDSKEEPER) + 1.0)
if ON("perf"):
    at(2, cam(EYE, far, 70))
    at(0.5, "stat unit")
    at(0.5, "br.perf.force 1")
    at(13, "br.perf.status")
    shot("p1_l0_farshore_medium", 1)
    at(1, "br.perf.force 3")
    at(13, "br.perf.status")
    shot("p2_l0_farshore_epic", 1)
    at(1, "stat unit")
    at(0.5, cam(EYE, (110.5, 0.0, -2.0), 70))
    at(8, "br.perf.status")
    shot("p3_l0_stage_epic", 1)
if ON("scope"):
    for k, ((x, y), _) in spots.items():
        tgt = (x, y, gz(x, y) + 1.2)
        d = math.hypot(x, y); b = math.degrees(math.atan2(y, x))
        L.append("# %s at %.0f m bearing %.2f" % (k, d, b))
        at(1, cam(EYE, tgt, fov_mag(6)))
        shot("s_%s_6x" % k, 4)
        at(1, cam(EYE, tgt, fov_mag(25)))
        shot("s_%s_25x" % k, 4)
    bh = (Lo.BOATHOUSE[0], Lo.BOATHOUSE[1], -0.5)
    L.append("# boathouse at %.0f m bearing %.2f" % (math.hypot(bh[0], bh[1]), math.degrees(math.atan2(bh[1], bh[0]))))
    at(1, cam(EYE, bh, fov_mag(5)))
    shot("s_boathouse_5x", 4)
    at(1, cam(EYE, bh, 40))
    shot("s_boathouse_naked_fov40")
    at(1, cam(EYE, far, 70))
    shot("s_l0_naked_fov70")
if ON("wide"):
    W = [("w1_aerial_sw", (-80, -90, 60), (150, 40, 0), 70),
         ("w2_photog_to_hotel", (Lo.PHOTOGRAPHER[0] - 2.4, Lo.PHOTOGRAPHER[1] - 0.6, gz(*Lo.PHOTOGRAPHER) + 1.9), (0, 0, 12), 45),
         ("w3_pierhead_to_boathouse", (313, 72, -2.6), (169, 42, -1.5), 60),
         ("w4_promenade", (100, -95, -1.3), (100, 20, -2.5), 70),
         ("w5_park_to_hotel", (80, 0, gz(80, 0) + 1.7), (-5, 0, 9), 70),
         ("w6_meadow_to_stand", (405, 90, gz(405, 90) + 1.7), (522, 158, 15), 60),
         ("w7_east_overview", (700, 300, 120), (200, 0, 0), 60),
         ("w8_boathouse_apron", (193, 55, -1.3), (169, 42, -1.0), 70),
         ("w11_promenade_water", (110, -40, -1.4), (330, 40, -4.0), 60),
         ("w9_lido_kiosk", (330, 110, gz(330, 110) + 1.7), (352, 92, 0), 70),
         ("w10_forest_edge_rifleman", (490, 132, gz(490, 132) + 1.7), (515, 155, 13), 70)]
    for name, e, a, f in W:
        at(1, cam(e, a, f))
        shot(name, 5)
if ON("dest"):
    # water: two .50 shots into the lake 10 m off the promenade quay (clear of the launch), stills 0.1 / 0.4 / 1.2 / 3 s
    e = (106.5, -42.0, -1.4)
    w1, w2 = (117.0, -42.0, Lo.WATER_Z), (119.0, -39.5, Lo.WATER_Z)
    at(1, cam(e, (117.0, -41.0, Lo.WATER_Z + 0.3), 50))
    at(3, "br.boom.Shoot m82 %s" % cm(*w1))
    shot("d0_water_splash_t010", 0.1)
    shot("d0_water_splash_t040", 0.3)
    at(0.2, "br.boom.Shoot m82 %s" % cm(*w2))
    shot("d0_water_splash2_t100", 1.0)
    shot("d0_water_ripples_t300", 2.0)
    # hotel ground-floor bay (front facade x = -5.2, bay at y -20)
    e = (22.0, -20.0, gz(22, -20) + 1.7)
    at(1, cam(e, (-5.2, -20.0, 3.5), 50))
    for dy, z in ((0, 3.5), (0.4, 4.0), (-0.4, 3.0), (0.0, 2.6), (0.2, 4.6), (-0.3, 3.8)):
        at(0.7, "br.boom.Shoot m82 %s" % cm(-5.4, -20.0 + dy, z))
    shot("d1_hotel_bay_hits", 3)
    at(0.5, "br.boom.Near %s 500" % cm(-5.4, -20.0, 3.5))
    # boathouse north wall bay (y 47), x 163.5 (ground storey, floor -3)
    e = (163.5, 58.0, -1.3)
    at(1, cam(e, (163.5, 47.0, -1.6), 60))
    for dx, z in ((0, -1.6), (0.4, -1.0), (-0.4, -2.0), (0.2, -0.5), (-0.2, -1.3)):
        at(0.7, "br.boom.Shoot m82 %s" % cm(163.5 + dx, 47.0, z))
    shot("d2_boathouse_bay_hits", 3)
    at(0.5, "br.boom.Near %s 500" % cm(163.5, 47.0, -1.5))
    # props: the motorcade SUV and a promenade bench
    e = (104.0, -64.0, -1.3)
    at(1, cam(e, (96.0, -56.0, -2.2), 60))
    at(1, "br.boom.Shoot ar15 %s" % cm(96.0, -56.0, -2.1))
    at(0.5, "br.boom.Shoot ar15 %s" % cm(95.5, -56.2, -1.9))
    at(0.5, "br.boom.Shoot m82 %s" % cm(96.3, -56.0, -2.3))
    at(0.5, "br.boom.Shoot m82 %s" % cm(96.0, -64.0, -2.6))
    at(0.5, "br.boom.Shoot m82 %s" % cm(95.8, -64.3, -2.5))
    shot("d3_suv_bench_hits", 3)
    at(0.5, "br.boom.Near %s 600" % cm(96.0, -60.0, -2.5))
    # 2 kg on the park lawn (landscape crater + dig), clear of the paths
    lx, ly = 62.0, 22.0
    e = (lx + 14.0, ly - 8.0, gz(lx, ly) + 4.0)
    at(1, cam(e, (lx, ly, gz(lx, ly)), 60))
    at(2, "br.boom.Explode %s 2.0" % cm(lx, ly, gz(lx, ly) + 0.05))
    shot("d4_lawn_explosion", 0.6)
    shot("d5_lawn_explosion_settled", 5)
    at(1, "br.terrain.Stats")
    at(0.5, "br.dest.Stats")
    at(0.5, "br.boom.Stats")
at(1, "br.map.Info")
at(2, "quit")
out = os.path.join(HERE, "tests", "cap_evidence.txt")
open(out, "w").write("\n".join(L) + "\n")
print("wrote", out, "%d lines, ends at %.0f s" % (len(L), t[0]))
