"""ENV2: forest-edge mantle points (shrubs / saplings / tall weeds in front of the tree line) from the 0.5 m canopy mask of the near
landscape (terrain/data/canopy.png, rows = z from -232, cols = x from -128).  Edge = canopy texels >= 0.5 next to open ground; points are
pushed 1-7 m outward (away from the canopy) and thinned to ~1 per 1.6 m of edge.  -> ue_scripts/env2/ue/edge_points.json"""
import json, os, numpy as np
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
C = np.asarray(Image.open(os.path.join(HERE, '..', 'terrain', 'data', 'canopy.png'))).astype(np.float32) / 255.0
H, W = C.shape; CT = 0.5
rng = np.random.default_rng(5)
def blur(a, sig):
    p = int(3 * sig) + 2; b = np.pad(a, p, mode='edge')
    ky = np.fft.fftfreq(b.shape[0])[:, None]; kx = np.fft.fftfreq(b.shape[1])[None, :]
    return np.real(np.fft.ifft2(np.fft.fft2(b) * np.exp(-2 * (np.pi * sig) ** 2 * (kx ** 2 + ky ** 2))))[p:-p, p:-p]
cb = blur(C, 4.0)                       # 2 m smoothed canopy
gy, gx = np.gradient(cb)
edge = (C >= 0.5) & (blur((C < 0.2).astype(np.float32), 2.0) > 0.08)
jj, ii = np.nonzero(edge)
sel = rng.random(len(jj)) < 0.16
pts = []
for j, i in zip(jj[sel], ii[sel]):
    g = np.array([gx[j, i], gy[j, i]]); n = np.linalg.norm(g)
    if n < 1e-4: continue
    out = -g / n                          # towards decreasing canopy
    d = rng.uniform(1.0, 7.0)
    x = -128.0 + (i + 0.5) * CT + out[0] * d
    z = -232.0 + (j + 0.5) * CT + out[1] * d
    # keep the range lanes / compound clear
    if -16.0 < x < 35.0 and z > -240.0: continue
    pts.append([round(float(x), 2), round(float(z), 2), round(float(d), 2)])
os.makedirs(os.path.join(HERE, 'ue'), exist_ok=True)
json.dump(pts, open(os.path.join(HERE, 'ue', 'edge_points.json'), 'w'))
print('edge texels', int(edge.sum()), 'points', len(pts))
