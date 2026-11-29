"""Berm boulder placements with ground heights from the Godot heightmaps (RangeWorld.height_at) -> rocks_place.json"""
import json, random, numpy as np
BR = '/mnt/c/Users/confido_employee/BallisticRange'
L = json.load(open(BR + '/range/data/layout.json'))
maps = []
for h in L['heightmaps']:
    a = np.fromfile(BR + '/range/data/' + h['file'].split('/')[-1], '<f4').reshape(h['nz'], h['nx']).astype(np.float64) * h['spacing']
    maps.append(dict(a=a, **h))
def height_at(x, z):
    for m in maps:
        sp = m['spacing']; fx = (x - m['x0']) / sp; fz = (z - m['z0']) / sp
        if 0 <= fx < m['nx'] - 1 and 0 <= fz < m['nz'] - 1:
            ix, iz = int(fx), int(fz); tx, tz = fx - ix, fz - iz; a = m['a']
            return float((a[iz, ix] * (1 - tx) + a[iz, ix + 1] * tx) * (1 - tz) + (a[iz + 1, ix] * (1 - tx) + a[iz + 1, ix + 1] * tx) * tz)
    return 0.0
IDS = ["namaqualand_boulder_05", "namaqualand_boulder_06", "boulder_01", "rock_07", "namaqualand_boulder_02"]
random.seed(21)
P = []
for z in (-2.6, -6.8, -11.5, -17.0, -22.5, -27.0):
    P.append((-7.3 - random.uniform(0.0, 0.3), z + random.uniform(-0.8, 0.8), random.choice(IDS[:2] + ["rock_07"]), random.uniform(0.45, 1.0), 0.3))
for z in (-4.0, -14.0, -24.5):
    P.append((-13.8, z, random.choice(IDS[:2]), random.uniform(0.8, 1.3), 0.35))
    P.append((-19.3, z + 2.0, random.choice(IDS[:2]), random.uniform(0.7, 1.2), 0.35))
for x in (-21.0, -18.5, -15.0, -12.2):
    P.append((x + random.uniform(-0.5, 0.5), -29.6 + random.uniform(-0.3, 0.2), random.choice(IDS), random.uniform(0.6, 1.4), 0.35))
for x in (-16.0, -12.5, -6.0, -2.0, 3.5):
    P.append((x + random.uniform(-0.8, 0.8), -107.3 + random.uniform(-0.4, 0.2), random.choice(["boulder_01", "namaqualand_boulder_02", "namaqualand_boulder_05"]), random.uniform(1.0, 2.0), 0.3))
out = [dict(x=x, z=z, y=height_at(x, z), id=i, size=s, embed=e, yaw=random.uniform(0, 360), tilt=[random.uniform(-6, 6), random.uniform(-6, 6)],
            sq=random.uniform(0.75, 1.0)) for x, z, i, s, e in P]
json.dump(out, open('rocks_place.json', 'w'), indent=0)
print(len(out), [round(o['y'], 2) for o in out])
