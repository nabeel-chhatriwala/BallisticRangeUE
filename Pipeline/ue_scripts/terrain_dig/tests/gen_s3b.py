# S3b (final verification, default Cinematic scalability): 200 ar15 rounds into one ground spot (close-up shots + depth
# every 50), 5 x 1 kg charges LYING ON THE CURRENT CRATER FLOOR (br.terrain.BlastGround), drum dropped in, clumps shot,
# a Cinematic GPU window, key H.  python3 gen_s3b.py <out> <ground z>
import sys, os
out, zg = sys.argv[1], float(sys.argv[2])
G = (1500.0, 400.0); B = (2500.0, -300.0)
L = [(9.0, "br.terrain.Stats"), (9.5, "r.VSync 0"), (9.5, "t.MaxFPS 0")]
def look(t, eye, tgt): L.append((t, "br.LookAt %.0f %.0f %.0f %.0f %.0f %.0f" % (eye + tgt)))
# ground spot: steep close-up (eye 1.3 m above, 1.2 m back-left) on the furrow centre
look(10.0, (G[0] - 20, G[1] - 130, zg + 135), (G[0] + 18, G[1], zg - 3))
L.append((11.0, "HighResShot 1600x900"))
t = 12.0
for i in range(200):
    L.append((t, "br.Fire ar15 %.0f %.0f %.0f %.0f %.0f %.0f" % (G[0] - 500, G[1], zg + 170, G[0], G[1], zg)))
    t += 0.12
    if (i + 1) % 50 == 0:
        L.append((t + 0.5, "br.terrain.Depth %.0f %.0f 60" % G))
        t += 1.0
L += [(t + 2.5, "HighResShot 1600x900")]
look(t + 3.0, (G[0] + 120, G[1] - 60, zg + 70), (G[0] + 20, G[1], zg - 6))   # low side view of the furrow
L += [(t + 4.0, "HighResShot 1600x900")]
t += 5.0
L.append((t, "br.Fire m700 %.0f %.0f %.0f %.0f %.0f %.0f" % (G[0] - 150, G[1], zg + 300, G[0] + 25, G[1], zg - 25)))
t += 1.0
# blast spot: 5 x 1 kg lying on the current ground / crater floor
look(t, (B[0] - 260, B[1] - 160, zg + 190), (B[0] - 20, B[1] - 10, zg - 10)); L.append((t + 1.0, "HighResShot 1600x900")); t += 2.0
for k in range(5):
    L.append((t, "br.terrain.BlastGround %.0f %.0f 1" % B))
    L.append((t + 3.0, "br.terrain.Depth %.0f %.0f 150" % B))
    if k in (0, 4):
        L.append((t + 3.5, "HighResShot 1600x900"))
    t += 4.5
for k in range(3):
    L.append((t + k * 1.5, "br.terrain.ShootClump %.0f %.0f 1500 m700" % B))
L.append((t + 5.0, "br.dest.Stats")); t += 6.0
L.append((t, "br.Spawn steel_drum at=%.0f,%.0f,%.0f" % (B[0], B[1], zg + 150)))
L.append((t + 6.0, "br.terrain.Probe %.0f %.0f" % B)); L.append((t + 6.5, "HighResShot 1600x900")); t += 7.5
# Cinematic GPU window with the dug ground in view
look(t, (1100, 100, zg + 300), (1700, 350, zg)); L.append((t + 3.0, "csvprofile start")); L.append((t + 13.0, "csvprofile stop")); t += 14.0
L.append((t, "br.terrain.Stats"))
look(t + 0.5, (G[0] - 20, G[1] - 130, zg + 135), (G[0] + 18, G[1], zg - 3))
L.append((t + 1.0, "br.Reset")); L.append((t + 3.0, "br.terrain.Stats")); L.append((t + 3.2, "br.terrain.Depth %.0f %.0f 150" % B))
L.append((t + 3.5, "HighResShot 1600x900")); L.append((t + 6.0, "quit"))
with open(os.path.join(out, "s3b.txt"), "w") as f:
    for tt, c in L:
        f.write("%.2f %s\n" % (tt, c))
print(len(L), L[-1])
