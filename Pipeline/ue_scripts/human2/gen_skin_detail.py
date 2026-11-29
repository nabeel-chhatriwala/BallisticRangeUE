# HUMANASSET: procedural, tileable skin micro-detail normal map (pores + fine cross-hatched relief), 512x512, CC0 (generated).
# Used by M_BRH_Skin as a detail normal tiled over the MakeHuman UV atlas (DetailTiling ~120 -> one tile ~ 2.5 cm of skin).
import numpy as np
from PIL import Image
N = 1024
rng = np.random.default_rng(1234)


def band_noise(f0, f1, aniso=None, power=-1.0):
    fx = np.fft.fftfreq(N)[None, :] * N; fy = np.fft.fftfreq(N)[:, None] * N
    if aniso is not None:
        c, s = np.cos(aniso), np.sin(aniso)
        u = fx * c + fy * s; v = -fx * s + fy * c
        r = np.sqrt((u * 0.35) ** 2 + (v * 1.6) ** 2)
    else:
        r = np.sqrt(fx ** 2 + fy ** 2)
    amp = np.where((r >= f0) & (r <= f1), (r + 1e-6) ** power, 0.0)
    ph = rng.uniform(0, 2 * np.pi, (N, N))
    h = np.real(np.fft.ifft2(amp * np.exp(1j * ph)))
    return h / (np.abs(h).max() + 1e-9)


h = 0.35 * band_noise(40, 180) + 0.25 * band_noise(16, 80, aniso=0.78) + 0.25 * band_noise(16, 80, aniso=-0.78) + 0.15 * band_noise(4, 16)
# pores: small pits on a jittered grid (density ~ 2-3 / mm^2 at 2.5 cm per tile)
pits = np.zeros((N, N))
yy, xx = np.mgrid[0:N, 0:N]
n_p = 5200
px = rng.uniform(0, N, n_p); py = rng.uniform(0, N, n_p); pr = rng.uniform(2.2, 4.4, n_p); pd = rng.uniform(0.5, 1.0, n_p)
for x, y, r, d in zip(px, py, pr, pd):
    x0, x1, y0, y1 = int(x - 4 * r), int(x + 4 * r) + 1, int(y - 4 * r), int(y + 4 * r) + 1
    gx = (np.arange(x0, x1) % N); gy = (np.arange(y0, y1) % N)
    dx = np.arange(x0, x1) - x; dy = np.arange(y0, y1) - y
    g = d * np.exp(-(dx[None, :] ** 2 + dy[:, None] ** 2) / (2 * r * r))
    pits[np.ix_(gy, gx)] += g
h = h * 0.6 - pits * 0.9
gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * 0.5
gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * 0.5
k = 2.2
n = np.dstack([-gx * k, -gy * k, np.ones_like(h)])
n /= np.linalg.norm(n, axis=2, keepdims=True)
img = ((n * 0.5 + 0.5) * 255).clip(0, 255).astype(np.uint8)
Image.fromarray(img, "RGB").save("/mnt/c/Users/confido_employee/ue_assets_human2/tex/T_BRH2_SkinDetail_N.png")
print("ok", img.mean(axis=(0, 1)))

cav = np.clip(1.0 - pits * 1.1, 0, 1)
rv = band_noise(2, 40); mo = band_noise(1, 9)
msk = np.dstack([cav, rv * 0.5 + 0.5, mo * 0.5 + 0.5])
Image.fromarray((msk * 255).clip(0, 255).astype(np.uint8), "RGB").save("/mnt/c/Users/confido_employee/ue_assets_human2/tex/T_BRH2_SkinDetail_M.png")
