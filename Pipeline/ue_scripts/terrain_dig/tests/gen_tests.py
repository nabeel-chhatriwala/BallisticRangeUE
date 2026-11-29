# TERRAIN test scripts (-BRScript=<file>: "<world seconds> <console command>" lines). Usage:
#   python3 gen_tests.py <out_dir> <ground_z_at_1500_400> [berm_x berm_y berm_z]
# s3.txt  : 200 real ar15 rounds into one ground spot (+ depth checks), 5 x 1 kg blasts at another spot, a steel drum dropped
#           into the blast crater, bullets at the crater floor, screenshots, key-H reset check
# perf.txt: S2 GPU windows (Medium scalability forced with console-priority sg.* sets): bench view + close-up view, with
#           dig patches in view; window B repeats with landscape.RenderNanite 0
import sys, os
out = sys.argv[1]
zg = float(sys.argv[2])
berm = [float(x) for x in sys.argv[3:6]] if len(sys.argv) >= 6 else None
SHOTS = "C:/Users/confido_employee/ue_shots/terrain_dig"
MEDIUM = ["sg.ShadowQuality 1", "sg.GlobalIlluminationQuality 1", "sg.ReflectionQuality 1", "sg.PostProcessQuality 1", "sg.EffectsQuality 1",
          "sg.AntiAliasingQuality 1", "sg.ShadingQuality 1", "sg.LandscapeQuality 1", "sg.ViewDistanceQuality 1", "sg.FoliageQuality 1",
          "sg.TextureQuality 1"]


def w(name, lines):
    with open(os.path.join(out, name), "w") as f:
        for t, c in lines:
            f.write("%.2f %s\n" % (t, c))


# ── S3 ─────────────────────────────────────────────────────────────────────────────────────────────────────────────
G = (1500.0, 400.0)       # ground spot (near landscape, 15 m downrange)
B = (2500.0, -300.0)      # blast spot (25 m downrange)
L = [(9.0, "br.terrain.Force 1"), (9.2, "br.terrain.Stats"), (9.4, "br.terrain.Probe %.0f %.0f" % G), (9.6, "br.terrain.Probe %.0f %.0f" % B),
     (10.0, "br.LookAt %.0f %.0f %.0f %.0f %.0f %.0f" % (G[0] - 260, G[1] - 120, zg + 170, G[0] - 95, G[1] - 44, zg)),
     (11.0, "HighResShot 1600x900"), (11.5, "br.terrain.Depth %.0f %.0f" % G)]
t = 12.0
for i in range(200):
    # shooter 5 m back, rifle at shoulder height: ~19 deg below the horizon
    L.append((t, "br.Fire ar15 %.0f %.0f %.0f %.0f %.0f %.0f" % (G[0] - 500, G[1], zg + 170, G[0], G[1], zg)))
    t += 0.12
    if (i + 1) % 50 == 0:
        L.append((t + 0.5, "br.terrain.Depth %.0f %.0f" % G))
        L.append((t + 0.6, "br.terrain.Stats"))
        t += 1.0
L += [(t + 1.0, "HighResShot 1600x900"), (t + 1.5, "br.terrain.Probe %.0f %.0f" % G)]
t += 3.0
# bullets at the crater floor (m700, steep, from above the spot) -> card: stopped by the patch, impact z below the old ground
L.append((t, "br.Fire m700 %.0f %.0f %.0f %.0f %.0f %.0f" % (G[0] - 150, G[1], zg + 300, G[0], G[1], zg - 20)))
L.append((t + 0.3, "br.Fire p17 %.0f %.0f %.0f %.0f %.0f %.0f" % (G[0] + 120, G[1] + 60, zg + 200, G[0], G[1], zg - 20)))
t += 1.0
# 5 x 1 kg blasts on the ground at B (the real blast path: br.Blast -> UBRDestructionSubsystem::ApplyBlast -> OnBlast)
L.append((t, "br.LookAt %.0f %.0f %.0f %.0f %.0f %.0f" % (B[0] - 480, B[1] - 260, zg + 260, B[0] - 215, B[1] - 115, zg)))
L.append((t + 1.0, "HighResShot 1600x900"))
t += 2.0
for k in range(5):
    L.append((t, "br.Blast %.0f %.0f %.0f 1" % (B[0], B[1], zg + 5)))
    L.append((t + 0.4, "HighResShot 1600x900") if k == 0 else (t + 0.4, "br.terrain.Stats"))
    L.append((t + 3.0, "br.terrain.Depth %.0f %.0f" % B))
    t += 4.0
L.append((t, "HighResShot 1600x900"))
# thrown clumps are fragments: shoot three of them (they must break / pulverize)
for k in range(3):
    L.append((t + 0.5 + k * 1.5, "br.terrain.ShootClump %.0f %.0f 1500 m700" % B))
L.append((t + 5.0, "br.dest.Stats"))
t += 5.5
# steel drum dropped into the blast crater
L.append((t + 1.0, "br.Spawn steel_drum at=%.0f,%.0f,%.0f" % (B[0], B[1], zg + 150)))
L.append((t + 7.0, "br.terrain.Probe %.0f %.0f" % B))
L.append((t + 7.2, "br.terrain.Probe %.0f %.0f" % (B[0] + 10, B[1] + 10)))
L.append((t + 7.5, "HighResShot 1600x900"))
t += 9.0
if berm:
    # Berm_2 (transverse backstop, X 2975..3725, Y -2720..-520): 200 ar15 rounds from 13 m in front into one face spot
    F0 = (1800.0, -1300.0, zg + 170.0)
    T0 = (3200.0, -1300.0, zg + 110.0)
    L.append((t, "br.LookAt %.0f %.0f %.0f %.0f %.0f %.0f" % (2450, -950, zg + 200, 2700, -1170, zg + 15)))
    L.append((t + 1.0, "HighResShot 1600x900"))
    t += 2.0
    for i in range(200):
        L.append((t, "br.Fire ar15 %.0f %.0f %.0f %.0f %.0f %.0f" % (F0 + T0)))
        t += 0.12
        if (i + 1) % 50 == 0:
            L.append((t + 0.3, "br.dest.Stats"))
            t += 0.6
    L.append((t + 1.0, "HighResShot 1600x900"))
    t += 3.0
L.append((t, "br.terrain.Stats"))
L.append((t + 0.3, "br.LookAt %.0f %.0f %.0f %.0f %.0f %.0f" % (G[0] - 260, G[1] - 120, zg + 170, G[0] - 95, G[1] - 44, zg)))
L.append((t + 0.5, "br.Reset"))
L.append((t + 2.0, "br.terrain.Stats"))
L.append((t + 2.5, "br.terrain.Probe %.0f %.0f" % G))
L.append((t + 3.0, "HighResShot 1600x900"))
L.append((t + 5.0, "quit"))
w("s3.txt", L)

# ── S2 perf ────────────────────────────────────────────────────────────────────────────────────────────────────────
P = [(6.0, c) for c in MEDIUM] + [(6.2, "r.VSync 0"), (6.2, "t.MaxFPS 0"), (8.0, "br.terrain.Force 1")]
# a few craters in view: 3 spots in front of the bench + a blast crater
for i, (x, y) in enumerate([(1500, 400), (1800, -200), (2200, 300), (900, 150)]):
    P.append((8.5 + 0.1 * i, "br.terrain.Dig %d %d 4 940 25 30 6" % (x, y)))
P.append((9.0, "br.terrain.Blast 2500 -300 %.0f 1" % (zg + 5)))
# window 1: bench view (player height), window 2: close-up looking down at the dug ground
P += [(11.0, "br.LookAt 0 0 %.0f 3000 0 %.0f" % (zg + 170, zg)), (14.0, "csvprofile start"), (24.0, "csvprofile stop"),
      (24.5, "HighResShot 1600x900"),
      (26.0, "br.LookAt 1100 100 %.0f 1700 350 %.0f" % (zg + 300, zg)), (29.0, "csvprofile start"), (39.0, "csvprofile stop"),
      (39.5, "HighResShot 1600x900"),
      (40.0, "landscape.RenderNanite 0"),
      (41.0, "br.LookAt 0 0 %.0f 3000 0 %.0f" % (zg + 170, zg)), (44.0, "csvprofile start"), (54.0, "csvprofile stop"),
      (54.5, "HighResShot 1600x900"),
      (56.0, "br.LookAt 1100 100 %.0f 1700 350 %.0f" % (zg + 300, zg)), (59.0, "csvprofile start"), (69.0, "csvprofile stop"),
      (69.5, "HighResShot 1600x900"),
      (70.0, "br.terrain.Stats"), (72.0, "quit")]
w("perf.txt", P)
print("wrote s3.txt (%d lines), perf.txt (%d lines) to %s" % (len(L), len(P), out))
