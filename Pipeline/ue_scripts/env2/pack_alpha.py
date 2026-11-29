# pack Poly Haven diffuse (jpg) + alpha (png) into RGBA png: python pack_alpha.py diff alpha out
# colour of transparent texels is bled from opaque neighbours (avoids dark fringes in mips)
import sys, numpy as np
from PIL import Image
d = Image.open(sys.argv[1]).convert('RGB'); a = Image.open(sys.argv[2]).convert('L').resize(d.size)
A = np.asarray(a).astype(np.float32) / 255.0
C = np.asarray(d).astype(np.float32)
w = (A > 0.5).astype(np.float32); acc = C * w[..., None]
for it in range(24):
    s = np.zeros_like(acc); n = np.zeros_like(w)
    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1), (2, 2), (-2, -2), (2, -2), (-2, 2)):
        s += np.roll(np.roll(acc * w[..., None], dy, 0), dx, 1); n += np.roll(np.roll(w, dy, 0), dx, 1)
    fill = (w == 0) & (n > 0)
    if not fill.any(): break
    acc[fill] = s[fill] / n[fill][..., None]; w[fill] = 1.0
mean = (C * (A > 0.5)[..., None]).sum((0, 1)) / max((A > 0.5).sum(), 1)
acc[w == 0] = mean
out = np.concatenate([np.clip(acc, 0, 255), A[..., None] * 255.0], -1).astype(np.uint8)
Image.fromarray(out, 'RGBA').save(sys.argv[3])
print('packed', sys.argv[3], d.size, 'coverage %.3f' % (A > 0.5).mean())
