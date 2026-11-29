"""Procedural textures the Godot range generates at runtime (range_world.gd _flag_texture/_sock_texture,
paper_target.gdshader) baked to PNG for UE.  ~/ai-video/venv/bin/python -I gen_textures.py
Paper textures are TILE-SHIFTED: texel (0,0) = paper centre, so the material samples UV_metres / size with wrap."""
import os, numpy as np
from PIL import Image

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'tex')
os.makedirs(OUT, exist_ok=True)


def flag(red):
    y, x = np.mgrid[0:128, 0:256].astype(float)
    upper = (y / 128.0) < (1.0 - x / 256.0)
    c = np.where(upper[..., None], [0.78, 0.2, 0.1], [0.92, 0.74, 0.2])
    if red:
        c = np.broadcast_to(np.array([0.74, 0.1, 0.07]), c.shape).copy()
    fx = (x / 256.0)[..., None]
    c = c + (np.array([0.86, 0.78, 0.68]) - c) * 0.22 * fx * fx
    n = 0.94 + 0.06 * np.sin(x * 0.9) * np.sin(y * 1.3) - 0.05 * np.maximum(0, np.sin(x * 0.11 + y * 0.07) * np.sin(y * 0.23 - x * 0.05))
    hem = ((y < 4) | (y > 123) | (x < 6)).astype(float)
    n = n * (1 - 0.1 * hem)
    return c * n[..., None]


def sock():
    y, x = np.mgrid[0:64, 0:256].astype(float)
    band = (x / 51.2).astype(int)
    c = np.where((band % 2 == 0)[..., None], [0.9, 0.4, 0.12], [0.86, 0.86, 0.83])
    c = c + (np.array([0.6, 0.56, 0.5]) - c) * (0.12 * x / 256.0)[..., None]
    n = 0.95 + 0.05 * np.sin(y * 0.8) - 0.04 * np.maximum(0, np.sin(x * 0.13 + y * 0.31))
    return c * n[..., None]


def srgb_img(c, path):
    Image.fromarray((np.clip(c, 0, 1) * 255 + 0.5).astype(np.uint8)).save(path)


def paper(size_m, px=2048):
    """sRGB colours as in the shader's source_color uniforms; pattern in metres, centre at texel (0,0)."""
    paper_col = np.array([0.905, 0.9, 0.87]); grid = np.array([0.30, 0.50, 0.72]); bold = np.array([0.12, 0.25, 0.45])
    orange = np.array([1.0, 0.38, 0.06])
    s = (np.arange(px) + 0.5) / px * size_m
    s = np.where(s > size_m / 2, s - size_m, s)            # tile shift: texel 0 = centre
    X, Y = np.meshgrid(s, s)
    fw = size_m / px
    rng = np.random.default_rng(3)
    col = np.broadcast_to(paper_col, X.shape + (3,)) * (0.95 + 0.08 * rng.random(X.shape))[..., None]

    def lines(period, w):
        d = np.minimum(np.abs((X / period + 0.5) % 1.0 - 0.5), 1) * period
        e = np.abs((Y / period + 0.5) % 1.0 - 0.5) * period
        c = lambda dd: 1.0 - np.clip((dd - (w * 0.5 - fw)) / (2 * fw), 0, 1)
        return np.maximum(c(d), c(e))

    def mix(col, c, a):
        return col + (np.asarray(c) - col) * a[..., None]
    col = mix(col, grid, lines(0.01, 0.0006) * 0.55)
    col = mix(col, grid * 0.85, lines(0.05, 0.0010) * 0.8)
    col = mix(col, bold, lines(0.10, 0.0016) * 0.95)
    r = np.hypot(X, Y)
    ring = lambda R, w: 1.0 - np.clip((np.abs(r - R) - (w * 0.5 - fw)) / (2 * fw), 0, 1)
    maxR = size_m * 0.32
    for i in range(1, 40):
        R = i * 0.025
        if R > maxR:
            break
        if R <= 0.05:
            continue
        col = mix(col, [0.06] * 3, ring(R, 0.0012))
    disc = 1.0 - np.clip((r - (0.05 - fw)) / (2 * fw), 0, 1)
    col = mix(col, [0.05] * 3, disc)
    col = mix(col, paper_col, ring(0.025, 0.0012) * disc)
    col = mix(col, orange, 1.0 - np.clip((r - (0.005 - fw)) / (2 * fw), 0, 1))
    for cx in (-1, 1):
        for cy in (-1, 1):
            dd = np.abs(X - cx * size_m * 0.36) + np.abs(Y - cy * size_m * 0.36)
            col = mix(col, orange, 1.0 - np.clip((dd - (0.02 - fw)) / (2 * fw), 0, 1))
    return col


srgb_img(flag(False), os.path.join(OUT, 'T_BR_Flag.png'))
srgb_img(flag(True), os.path.join(OUT, 'T_BR_FlagRed.png'))
srgb_img(sock(), os.path.join(OUT, 'T_BR_Sock.png'))
for s in (0.6, 1.0):
    srgb_img(paper(s), os.path.join(OUT, 'T_BR_Paper_%03d.png' % int(round(s * 100))))
print('ok', os.listdir(OUT))


# chain-link wire: diffuse + separate opacity (dropped by the glTF variant) + KHR_texture_transform rotation 90 deg
# baked in, so the UE material samples UV * 4 (see props/chainlink.gdshader: uv' = (4v, -4u) + integer offset)
CL = '/mnt/c/Users/confido_employee/BallisticRange/range/models/props/modular_chainlink_fence/textures/modular_chainlink_fence_wire_'


def rot_cl(a):
    n = a.shape[0]
    return a[(-np.arange(n)) % n].transpose(1, 0, *range(2, a.ndim))


d = np.asarray(Image.open(CL + 'diff_1k.jpg').convert('RGB'))
o = np.asarray(Image.open(CL + 'opacity_1k.png').convert('L'))
Image.fromarray(rot_cl(np.dstack([d, o]))).save(os.path.join(OUT, 'T_BR_ChainlinkWire_D.png'))
arm = np.asarray(Image.open(CL + 'arm_1k.jpg').convert('RGB'))
Image.fromarray(rot_cl(arm)).save(os.path.join(OUT, 'T_BR_ChainlinkWire_ARM.png'))
print('chainlink ok')
