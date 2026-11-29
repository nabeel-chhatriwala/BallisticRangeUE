# LAKE: procedural water textures (run in WSL: ~/ai-video/venv/bin/python -I gen_textures.py)
#   T_BRW_WaveN.png    tileable normal map of a fetch-limited wind sea (FFT of a JONSWAP-like spectrum, 4 m tile, 1024^2)
#   T_BRW_DetailN.png  tileable capillary / short-gravity ripples (0.9 m tile, 512^2, broad directional spread)
#   T_BRW_Foam.png     tileable foam / bubble pattern (R) + soft blob noise (G) + fine noise (B), 512^2
#   T_BRW_Caustics.png tileable caustics: sun rays refracted through the wave height field onto a plane 0.6 m below
#   T_BRW_Spray.png    4x4 atlas of spray / droplet-cluster sprites (white, alpha), 1024^2
import os, math
import numpy as np
from PIL import Image

OUT = '/mnt/c/Users/confido_employee/ue_scripts/lake/tex/'
os.makedirs(OUT, exist_ok=True)
rng = np.random.default_rng(1234)
G = 9.81


def spectrum_field(N, L, U, fetch, spread_pow, kmin_cut, kmax_cut, seed):
    """complex Fourier amplitudes of a random sea surface (height, metres) on an N^2 periodic grid of size L"""
    r = np.random.default_rng(seed)
    k1 = 2 * np.pi * np.fft.fftfreq(N, d=L / N)
    KX, KY = np.meshgrid(k1, k1)
    K = np.hypot(KX, KY)
    K[0, 0] = 1e-6
    # JONSWAP peak for a fetch-limited sea: g Tp / U = 0.286 (g F / U^2)^(1/3)
    Tp = 0.286 * (G * fetch / U ** 2) ** (1 / 3) * U / G
    wp = 2 * np.pi / Tp
    w = np.sqrt(G * K + 0.074 / 1000 * K ** 3)          # capillary-gravity dispersion
    alpha = 0.076 * (U ** 2 / (fetch * G)) ** 0.22
    sigma = np.where(w <= wp, 0.07, 0.09)
    gamma = 3.3 ** np.exp(-((w - wp) ** 2) / (2 * sigma ** 2 * wp ** 2))
    S = alpha * G ** 2 / np.maximum(w, 1e-3) ** 5 * np.exp(-1.25 * (wp / np.maximum(w, 1e-3)) ** 4) * gamma   # S(w)
    # S(k) via dw/dk, directional spreading around +X (both directions slightly, mostly downwind)
    dwdk = (G + 3 * 0.074 / 1000 * K ** 2) / (2 * np.maximum(w, 1e-3))
    th = np.arctan2(KY, KX)
    D = np.maximum(np.cos(th / 2) ** 2, 0) ** spread_pow
    D = D / D.mean()
    Sk = S * dwdk / np.maximum(K, 1e-6) * D
    # capillary tail boost (short ripples carry the glitter) + cut-offs
    Sk *= np.exp(-(kmin_cut / K) ** 4) * np.exp(-(K / kmax_cut) ** 2)
    Sk[0, 0] = 0
    dk = 2 * np.pi / L
    amp = np.sqrt(Sk * dk * dk / 2)
    H = amp * (r.normal(size=(N, N)) + 1j * r.normal(size=(N, N)))
    return H, KX, KY


def normals_from(H, KX, KY, N):
    sx = np.real(np.fft.ifft2(1j * KX * H)) * N * N
    sy = np.real(np.fft.ifft2(1j * KY * H)) * N * N
    h = np.real(np.fft.ifft2(H)) * N * N
    return h, sx, sy


def save_normal(sx, sy, name, target_rms):
    s = np.sqrt((sx ** 2 + sy ** 2).mean())
    k = target_rms / s
    sx *= k; sy *= k
    n = np.stack([-sx, -sy, np.ones_like(sx)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    img = ((n * 0.5 + 0.5) * 255 + 0.5).clip(0, 255).astype(np.uint8)
    Image.fromarray(img).save(OUT + name)
    print(name, 'slope rms scale', k)
    return k


# ---------------------------------------------------------------- wave normals
N = 1024; L = 4.0
H, KX, KY = spectrum_field(N, L, U=6.0, fetch=150.0, spread_pow=6, kmin_cut=2 * np.pi / 3.5, kmax_cut=2 * np.pi / 0.018, seed=11)
h, sx, sy = normals_from(H, KX, KY, N)
save_normal(sx.copy(), sy.copy(), 'T_BRW_WaveN.png', 0.16)
h_wave = h.copy(); sx_wave = sx.copy(); sy_wave = sy.copy()

N2 = 512; L2 = 0.9
H2, KX2, KY2 = spectrum_field(N2, L2, U=6.0, fetch=150.0, spread_pow=1, kmin_cut=2 * np.pi / 0.6, kmax_cut=2 * np.pi / 0.008, seed=23)
_, sx2, sy2 = normals_from(H2, KX2, KY2, N2)
save_normal(sx2, sy2, 'T_BRW_DetailN.png', 0.12)

# ---------------------------------------------------------------- foam (R: cellular bubbles, G: soft blobs, B: fine noise)
M = 512


def tile_noise(M, scale, seed, octaves=4):
    r = np.random.default_rng(seed)
    out = np.zeros((M, M))
    a = 1.0; tot = 0
    for o in range(octaves):
        n = max(2, int(scale * 2 ** o))
        g = r.random((n, n))
        img = np.array(Image.fromarray((g * 255).astype(np.uint8)).resize((M, M), Image.BICUBIC)).astype(np.float64) / 255.0
        # periodic: build from a wrapped low-res grid
        gw = np.pad(g, ((0, 1), (0, 1)), mode='wrap')
        xs = np.linspace(0, n, M, endpoint=False)
        i0 = np.floor(xs).astype(int); t = xs - i0
        t = t * t * (3 - 2 * t)
        A = gw[i0][:, i0] * (1 - t)[None, :] + gw[i0][:, i0 + 1] * t[None, :]
        B = gw[i0 + 1][:, i0] * (1 - t)[None, :] + gw[i0 + 1][:, i0 + 1] * t[None, :]
        img = A * (1 - t)[:, None] + B * t[:, None]
        out += a * img; tot += a; a *= 0.5
    return out / tot


# cellular (worley) bubbles, periodic
pts = rng.random((260, 2)) * M
yy, xx = np.mgrid[0:M, 0:M].astype(np.float64)
d1 = np.full((M, M), 1e9); d2 = np.full((M, M), 1e9)
for p in pts:
    for ox in (-M, 0, M):
        for oy in (-M, 0, M):
            d = np.hypot(xx - p[0] - ox, yy - p[1] - oy)
            m = d < d1
            d2 = np.where(m, d1, np.minimum(d2, d)); d1 = np.where(m, d, d1)
cell = np.clip((d2 - d1) / 6.0, 0, 1)                 # bright rims between bubbles
lace = 1.0 - cell
blob = tile_noise(M, 3, 5, 4)
fine = tile_noise(M, 24, 9, 3)
foam = np.clip(lace ** 1.5 * (0.55 + 0.9 * fine) * np.clip((blob - 0.3) * 2.2, 0, 1), 0, 1)
img = np.stack([foam, blob, fine], -1)
Image.fromarray((img * 255).astype(np.uint8)).save(OUT + 'T_BRW_Foam.png')

# ---------------------------------------------------------------- caustics (photon splat through the 4 m wave tile)
C = 512
depth = 1.2
n_ior = 1.0 / 1.33
# slopes of the wave tile low-passed to the gravity waves that focus light (lambda > 12 cm), at C resolution
Kc = np.hypot(KX, KY)
Hl = H * np.exp(-(Kc / (2 * np.pi / 0.12)) ** 2)
_, sxl, syl = normals_from(Hl, KX, KY, N)
f = N // C
nrm = 0.09 / np.sqrt((sxl ** 2 + syl ** 2).mean())
sxc = sxl.reshape(C, f, C, f).mean((1, 3)) * nrm
syc = syl.reshape(C, f, C, f).mean((1, 3)) * nrm
acc = np.zeros((C, C))
sub = 4
for oy in range(sub):
    for ox in range(sub):
        py, px = np.mgrid[0:C, 0:C].astype(np.float64)
        px += (ox + 0.5) / sub; py += (oy + 0.5) / sub
        nx_ = -sxc; ny_ = -syc; nz_ = np.ones_like(nx_)
        nl = np.sqrt(nx_ ** 2 + ny_ ** 2 + nz_ ** 2); nx_ /= nl; ny_ /= nl; nz_ /= nl
        # incident straight down (0,0,-1): refracted direction t = n_ior*i + (n_ior*c - sqrt(1 - n_ior^2 (1-c^2))) * n, c = -n.i
        c = nz_
        k = n_ior * c - np.sqrt(1 - n_ior ** 2 * (1 - c ** 2))
        tx = k * nx_; ty = k * ny_; tz = -n_ior + k * nz_
        dx = tx / -tz * depth / (L / C); dy = ty / -tz * depth / (L / C)
        X = np.floor(px + dx).astype(int) % C; Y = np.floor(py + dy).astype(int) % C
        np.add.at(acc, (Y, X), 1.0)
acc /= sub * sub
from scipy import ndimage
acc = ndimage.gaussian_filter(acc, 0.8, mode='wrap')
caus = np.clip((acc - 0.5) / 2.5, 0, 1) ** 0.85
Image.fromarray((caus * 255).astype(np.uint8)).save(OUT + 'T_BRW_Caustics.png')
print('caustics mean', caus.mean())

# ---------------------------------------------------------------- spray atlas 4x4 (white, alpha)
# aerated white water: a dense, ragged plume body (fractal noise shaped by a soft column / blob envelope, ~45 % coverage
# inside the sprite so it survives mip averaging when small), fibrous edges and a scatter of droplets
A = 1024; cs = A // 4
atlas = np.zeros((A, A, 4))
for ci in range(16):
    r = np.random.default_rng(100 + ci)
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float64) / cs - 0.5
    kind = ci % 4
    if kind in (0, 1):      # column / jet: taller than wide
        env = np.exp(-((xx / (0.27 + 0.06 * r.random())) ** 2 + (yy / 0.5) ** 2) * 1.4)
    elif kind == 2:         # blob
        env = np.exp(-((xx / 0.4) ** 2 + (yy / 0.4) ** 2) * 1.5)
    else:                   # fan / sheet: wider at the top
        w = 0.14 + 0.32 * np.clip(0.5 - yy, 0, 1)
        env = np.exp(-((xx / w) ** 2) * 1.5) * np.exp(-((yy / 0.55) ** 2) * 1.2)
    n = tile_noise(cs, 5 + ci % 3, 300 + ci, 5)
    n2 = tile_noise(cs, 18, 500 + ci, 3)
    body = np.clip((env * (0.6 + 0.9 * n) - 0.3) * 2.0, 0, 1) * (0.75 + 0.25 * n2)
    img = body
    # fibres along the plume
    for s_ in range(int(6 + 6 * r.random())):
        x0 = r.normal(0, 0.1); w = r.uniform(0.004, 0.012); ang = r.normal(0, 0.3)
        l0, l1 = sorted(r.uniform(-0.45, 0.4, 2))
        u = (xx - x0) * math.cos(ang) - yy * math.sin(ang)
        v = (xx - x0) * math.sin(ang) + yy * math.cos(ang)
        m = np.exp(-(u / w) ** 2) * np.clip(np.minimum(v - l0, l1 - v) / 0.05, 0, 1)
        img = np.maximum(img, m * r.uniform(0.3, 0.6))
    # droplets around
    for s_ in range(int(30 + 30 * r.random())):
        cx, cy = r.normal(0, 0.2, 2); rad = r.uniform(0.006, 0.02)
        m = np.exp(-(((xx - cx) ** 2 + (yy - cy) ** 2) / rad ** 2) * 2.5)
        img = np.maximum(img, m * r.uniform(0.6, 1.0))
    edge = np.clip((0.5 - np.maximum(np.abs(xx), np.abs(yy))) / 0.05, 0, 1)
    img = np.clip(img * edge, 0, 1)
    shade = np.clip(0.75 + 0.35 * n2 - 0.25 * np.clip(yy + 0.2, 0, 1), 0, 1)   # slightly darker underside
    gy, gx = divmod(ci, 4)
    atlas[gy * cs:(gy + 1) * cs, gx * cs:(gx + 1) * cs, 0] = shade
    atlas[gy * cs:(gy + 1) * cs, gx * cs:(gx + 1) * cs, 1] = shade
    atlas[gy * cs:(gy + 1) * cs, gx * cs:(gx + 1) * cs, 2] = shade
    atlas[gy * cs:(gy + 1) * cs, gx * cs:(gx + 1) * cs, 3] = img
Image.fromarray((atlas * 255).astype(np.uint8)).save(OUT + 'T_BRW_Spray.png')
print('spray coverage', atlas[..., 3].mean())
print('done')
