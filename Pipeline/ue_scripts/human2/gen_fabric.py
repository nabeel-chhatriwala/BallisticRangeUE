# LOOK (wave 5): procedural tileable fabric / leather detail maps (CC0, generated). 512 px tiles.
# T_BRH2_Fabric<kind>_N.png (normal) and _M.png (R = thread cavity AO, G = roughness variation, B = tone variation)
import numpy as np
from PIL import Image
N = 512
rng = np.random.default_rng(99)
yy, xx = np.mgrid[0:N, 0:N] / N


def band(f0, f1, power=-1.0):
    fx = np.fft.fftfreq(N)[None, :] * N; fy = np.fft.fftfreq(N)[:, None] * N
    r = np.sqrt(fx ** 2 + fy ** 2)
    amp = np.where((r >= f0) & (r <= f1), (r + 1e-6) ** power, 0.0)
    h = np.real(np.fft.ifft2(amp * np.exp(1j * rng.uniform(0, 2 * np.pi, (N, N)))))
    return h / (np.abs(h).max() + 1e-9)


def save(kind, h, rough, tone, k=3.0):
    gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * 0.5 * N / 64
    gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * 0.5 * N / 64
    n = np.dstack([-gx * k, -gy * k, np.ones_like(h)]); n /= np.linalg.norm(n, axis=2, keepdims=True)
    d = "/mnt/c/Users/confido_employee/ue_assets_human2/tex/"
    Image.fromarray(((n * 0.5 + 0.5) * 255).clip(0, 255).astype(np.uint8), "RGB").save(d + "T_BRH2_Fabric%s_N.png" % kind)
    hn = (h - h.min()) / (h.max() - h.min() + 1e-9)
    m = np.dstack([0.45 + 0.55 * hn, rough * 0.5 + 0.5, tone * 0.5 + 0.5])
    Image.fromarray((m * 255).clip(0, 255).astype(np.uint8), "RGB").save(d + "T_BRH2_Fabric%s_M.png" % kind)


fib = band(60, 200, -0.5)
# woven twill (denim / cotton work cloth): 32 threads per tile, diagonal float pattern, per-thread thickness jitter
k = 32
jx = rng.uniform(0.8, 1.2, k)[np.floor(xx * k).astype(int) % k]; jy = rng.uniform(0.8, 1.2, k)[np.floor(yy * k).astype(int) % k]
warp = (0.5 + 0.5 * np.cos(2 * np.pi * xx * k)) * jx; weft = (0.5 + 0.5 * np.cos(2 * np.pi * yy * k)) * jy
over = (np.floor(xx * k) + np.floor(yy * k)) % 4 < 2
h = np.where(over, warp, weft) + 0.12 * fib
save("Weave", h, band(2, 30) * 0.7 + 0.3 * fib, band(1, 8))
# knit / jersey: columns of V stitches
cx, cy = 28, 36
u = xx * cx; v = yy * cy
col = np.floor(u); loc = u - col
ridge = 1 - np.abs(2 * loc - 1)
slant = (v + (ridge - 0.5) * 0.7 + (col % 2) * 0.5) % 1.0
h = ridge ** 0.8 * (0.55 + 0.45 * np.sin(2 * np.pi * slant)) + 0.10 * fib
save("Knit", h, band(2, 24), band(1, 6), k=2.5)
# leather grain
c = np.abs(band(10, 40)) ** 0.6
h = -c + 0.25 * band(30, 120)
save("Leather", h, band(2, 20), band(1, 6), k=1.6)
print("ok")
