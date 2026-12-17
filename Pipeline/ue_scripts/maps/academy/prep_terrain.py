# W14 ACADEMY step 1 (numpy, WSL): heightfields, landscape hole mask, splat maps, canopy mask and the ground-z sampler.
#   ~/ai-video/venv/bin/python -I prep_terrain.py
# Writes data/: near.r16 (1017^2, 0.25 m, Range_Main's near frame), far.r16 + far_holes.r8 (1135^2, 2 m), splat_{near,mid,far}.png,
# splat2_{near,mid}.png, canopy.png, meta.json, heights.npz (quantised grids for the exact ground sampler), preview_*.png
import json, math, os, sys
import numpy as np
from PIL import Image
from scipy.interpolate import PchipInterpolator
from scipy.ndimage import gaussian_filter, distance_transform_edt

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import layout as LY

OUT = HERE + "/data"
os.makedirs(OUT, exist_ok=True)
RNG = np.random.default_rng(1214)

from prep_terrain_lib import *

# ------------------------------------------------------------------------------------------------ grids
def quant(h_m, zloc_cm, scalez):
    v = np.round((h_m * 100.0 - zloc_cm) * 128.0 / scalez + 32768.0)
    assert v.min() >= 0 and v.max() <= 65535, (v.min(), v.max())
    return v.astype(np.uint16)


def dequant(v, zloc_cm, scalez):
    return ((v.astype(np.float64) - 32768.0) * scalez / 128.0 + zloc_cm) / 100.0


F = LY.FAR; N = LY.NEAR
NF = LY.far_size(); NN = LY.near_size()
fx = F["x0"] + F["quad"] * np.arange(NF)            # columns (UE X)
fy = F["y0"] + F["quad"] * np.arange(NF)            # rows (UE Y)
FXg, FYg = np.meshgrid(fx, fy, indexing="xy")       # [row=Y, col=X]
Hf = terrain(FXg, FYg)

# roads graded on the far grid: blend toward a gaussian-smoothed copy (sigma 10 m) within the road corridor
Hs = gaussian_filter(Hf, 5.0)
road_w = np.zeros_like(Hf)
for r in LY.ROADS:
    d = poly_dist(FXg, FYg, r["pts"])
    road_w = np.maximum(road_w, 1.0 - smooth01((d - r["w"] * 0.5 - 1.0) / 6.0))
pw_far, _ = platform_w(FXg, FYg)
road_w *= (1.0 - pw_far)
Hf = Hf * (1.0 - road_w) + Hs * road_w
Qf = quant(Hf, F["zloc_cm"], F["zscale"])
Qf.tofile(OUT + "/far.r16")
Hf_q = dequant(Qf, F["zloc_cm"], F["zscale"])

# near (Range_Main frame): exact design heights, border ramps to the far surface (triangle-interpolated)
nx = N["x0"] + N["quad"] * np.arange(NN)
ny = N["y0"] + N["quad"] * np.arange(NN)
NXg, NYg = np.meshgrid(nx, ny, indexing="xy")
Hn = terrain(NXg, NYg)


def tri_sample(Hq, x0, y0, q, X, Y):
    """UE landscape surface: per quad split along the (0,0)-(1,1) diagonal (u = X frac, v = Y frac)"""
    c = (X - x0) / q; r = (Y - y0) / q
    n = Hq.shape[0]
    c0 = np.clip(np.floor(c).astype(np.int64), 0, n - 2); r0 = np.clip(np.floor(r).astype(np.int64), 0, n - 2)
    u = np.clip(c - c0, 0, 1); v = np.clip(r - r0, 0, 1)
    h00 = Hq[r0, c0]; h01 = Hq[r0, c0 + 1]; h10 = Hq[r0 + 1, c0]; h11 = Hq[r0 + 1, c0 + 1]
    return np.where(u >= v, h00 + (h01 - h00) * u + (h11 - h01) * v, h00 + (h10 - h00) * v + (h11 - h10) * u)


Hfar_at_near = tri_sample(Hf_q, F["x0"], F["y0"], F["quad"], NXg, NYg)
span = N["quad"] * (NN - 1)
edge = np.minimum.reduce([NXg - N["x0"], N["x0"] + span - NXg, NYg - N["y0"], N["y0"] + span - NYg])
wb = smooth01(edge / 3.0)
Hn_b = Hfar_at_near * (1 - wb) + Hn * wb
assert Hn_b.min() > -20.4 and Hn_b.max() < 20.4, (Hn_b.min(), Hn_b.max())
Qn = quant(Hn_b, N["zloc_cm"], N["zscale"])
Qn.tofile(OUT + "/near.r16")
Hn_q = dequant(Qn, N["zloc_cm"], N["zscale"])

# far visibility holes under the near landscape (quads whose min corner lies inside the near rect)
c_a = int(round((N["x0"] - F["x0"]) / F["quad"])); c_b = int(round((N["x0"] + span - F["x0"]) / F["quad"]))
r_a = int(round((N["y0"] - F["y0"]) / F["quad"])); r_b = int(round((N["y0"] + span - F["y0"]) / F["quad"]))
holes = np.zeros((NF, NF), np.uint8)
holes[r_a:r_b, c_a:c_b] = 255
holes.tofile(OUT + "/far_holes.r8")
np.savez_compressed(OUT + "/heights.npz", far=Hf_q.astype(np.float32), near=Hn_q.astype(np.float32))


def ground(X, Y):
    """exact rendered/collision ground (m) at world X, Y: the near landscape inside its interior, else the far one"""
    X = np.asarray(X, np.float64); Y = np.asarray(Y, np.float64)
    hf = tri_sample(Hf_q, F["x0"], F["y0"], F["quad"], X, Y)
    inside = (X > N["x0"]) & (X < N["x0"] + span) & (Y > N["y0"]) & (Y < N["y0"] + span)
    hn = tri_sample(Hn_q, N["x0"], N["y0"], N["quad"], X, Y)
    return np.where(inside, hn, hf)


meta = dict(
    far=dict(file="far.r16", holes="far_holes.r8", size=NF, sections=F["sections"], quads=F["qps"],
             location_cm=[F["x0"] * 100.0, F["y0"] * 100.0, F["zloc_cm"]], scale=[F["quad"] * 100.0, F["quad"] * 100.0, F["zscale"]]),
    near=dict(file="near.r16", size=NN, sections=N["sections"], quads=N["qps"],
              location_cm=[N["x0"] * 100.0, N["y0"] * 100.0, N["zloc_cm"]], scale=[N["quad"] * 100.0, N["quad"] * 100.0, N["zscale"]]),
    heights_m=[float(Hf_q.min()), float(Hf_q.max())],
)


def write_splat(name, X, Y, which):
    rows = []
    s_all = []; s2_all = []
    CH = 256
    for r0 in range(0, X.shape[0], CH):
        s, s2 = paint(X[r0:r0 + CH], Y[r0:r0 + CH])
        s_all.append(s); s2_all.append(s2)
    s = np.concatenate(s_all, 0); s2 = np.concatenate(s2_all, 0)
    Image.fromarray((s * 255 + 0.5).astype(np.uint8), "RGBA").save(OUT + "/splat_%s.png" % name)
    if which:
        Image.fromarray((s2 * 255 + 0.5).astype(np.uint8), "RGBA").save(OUT + "/splat2_%s.png" % name)
    return s, s2


# near: godot x -128..128, z -232..24 ; mid: x -1024..1024, z -2304..256 ; far: x -4096..4096, z -6144..2048
Xn, Yn = splat_grid(-128.0, -232.0, 256.0, 256.0, 2048, 2048)
sn, s2n = write_splat("near", Xn, Yn, True)
Xm, Ym = splat_grid(-1024.0, -2304.0, 2048.0, 2560.0, 2048, 2560)
sm, s2m = write_splat("mid", Xm, Ym, True)
Xf, Yf = splat_grid(-4096.0, -6144.0, 8192.0, 8192.0, 1024, 1024)
sf, _ = write_splat("far", Xf, Yf, False)
print("splats written")

# preview: mid splat as colours + contours + markers (row 0 = far downrange: flip so +X is up)
def preview():
    s = sm; s2 = s2m
    lawn = np.array([0.33, 0.45, 0.18]); mead = np.array([0.55, 0.58, 0.30]); dirtc = np.array([0.50, 0.38, 0.25])
    gravc = np.array([0.62, 0.62, 0.60]); forc = np.array([0.10, 0.22, 0.08]); roadc = np.array([0.25, 0.25, 0.27])
    c = lawn * np.ones(s.shape[:2] + (3,))
    c = c * (1 - s[..., :1]) + mead * s[..., :1]
    c = c * (1 - s[..., 3:4]) + forc * s[..., 3:4]
    c = c * (1 - s[..., 1:2]) + dirtc * s[..., 1:2]
    c = c * (1 - s[..., 2:3]) + gravc * s[..., 2:3]
    road = np.minimum(s[..., 2:3], s2[..., 0:1])
    c = c * (1 - road) + roadc * road
    Hm = ground(Xm, Ym)
    cont = (np.abs((Hm / 5.0) - np.round(Hm / 5.0)) < 0.04)
    c[cont] *= 0.6
    im = Image.fromarray((np.clip(c, 0, 1) * 255).astype(np.uint8), "RGB")
    from PIL import ImageDraw
    d = ImageDraw.Draw(im)

    def px(xw, yw):
        return ((yw + 1024.0) / 2048.0 * 2048, (2304.0 - xw) / 2560.0 * 2560)
    for k, (xw, yw) in LY.POSTS.items():
        u, v = px(xw, yw); d.ellipse([u - 5, v - 5, u + 5, v + 5], outline=(255, 0, 0), width=2); d.text((u + 6, v - 6), k, fill=(255, 0, 0))
    for k, (xw, yw) in list(LY.UKD.items()) + list(LY.GLINT.items()) + list(LY.KD.items()):
        u, v = px(xw, yw); d.rectangle([u - 2, v - 2, u + 2, v + 2], fill=(255, 255, 255)); d.text((u + 3, v), k, fill=(255, 255, 0))
    for k, lm in LY.LANDMARKS.items():
        u, v = px(*lm["c"]); d.ellipse([u - 3, v - 3, u + 3, v + 3], outline=(0, 255, 255)); d.text((u + 4, v + 4), k, fill=(0, 255, 255))
    for (a, b) in [(LY.WEDGE[0], None), (LY.WEDGE[1], None)]:
        e = LY.polar(LY.WEDGE[2], a)
        d.line([px(0, 0), px(*e)], fill=(255, 128, 0), width=1)
    im.crop((0, 0, 2048, 2560)).save(OUT + "/preview_mid.png")
    # zooms: campus + pistol, rifle near
    im.crop((int(px(0, -520)[0]), int(px(300, 0)[1]), int(px(0, 60)[0]), int(px(-140, 0)[1]))).save(OUT + "/preview_campus.png")


preview()
print("heights far %.1f..%.1f near %.2f..%.2f" % (Hf_q.min(), Hf_q.max(), Hn_q.min(), Hn_q.max()))
json.dump(meta, open(OUT + "/meta.json", "w"), indent=1)
print("PREP_TERRAIN_DONE")
# near-field environment mask (Range_Main's T_Env2_NearMask frame: 1024^2, 0.25 m, godot x -128..128, z -232..24; row <-> z = -X)
#   R = low-spot wetness, G = wear / compaction, B = tyre ruts, A = unmown long grass
def env_mask():
    Xe, Ye = splat_grid(-128.0, -232.0, 256.0, 256.0, 1024, 1024)
    h = ground(Xe, Ye)
    low = gaussian_filter(h, 24.0) - h
    R = smooth01((low - 0.03) / 0.12) * (1.0 - smooth01(berms(Xe, Ye) / 0.3))
    n = fbm(Xe / 2.5, Ye / 2.5, 2, 51)
    G = np.zeros_like(h)
    G = np.maximum(G, ((Xe > 0.3) & (Xe < 4.0) & (np.abs(Ye) < 16.8)) * (0.75 + 0.25 * n))           # firing-point apron
    G = np.maximum(G, (rect_sd(Xe, Ye, -11.5, 18.5, -6.5, 23.5) < 0) * 0.8)                          # tower base
    for d in (100.0, 200.0):
        dd, _ = seg_dist(Xe, Ye, (2.0, -15.0), (d - 1.0, -15.0))
        G = np.maximum(G, (1.0 - smooth01((dd - 0.35) / 0.5)) * 0.65 * (0.6 + 0.4 * n))             # target walks
        G = np.maximum(G, (1.0 - smooth01((np.hypot(Xe - d, Ye + 15.0) - 1.2) / 1.5)) * 0.9)
    B = np.zeros_like(h)
    for r in LY.ROADS:
        if r["surf"] != "gravel":
            continue
        dd = poly_dist(Xe, Ye, r["pts"])
        for off in (-0.8, 0.8):
            B = np.maximum(B, (1.0 - smooth01((np.abs(dd - abs(off)) - 0.18) / 0.25)) * (dd < r["w"] * 0.5))
    A = np.zeros_like(h)
    bh = berms(Xe, Ye)
    A = np.maximum(A, smooth01(bh / 0.4) * (1.0 - smooth01((bh - 1.2) / 0.6)) * 0.9)                 # berm feet
    for (fx_, fy_) in [(xx, LY.FLAGS_Y) for xx in LY.FLAGS_KD] + [(d, LY.KD_Y + LY.KD_BOARD_DY) for d in LY.KD_DIST]:
        A = np.maximum(A, 1.0 - smooth01((np.hypot(Xe - fx_, Ye - fy_) - 0.4) / 0.9))
    shed = rect_sd(Xe, Ye, LY.SHED["x0"], LY.SHED["y0"], LY.SHED["x1"], LY.SHED["y1"])
    A = np.maximum(A, (1.0 - smooth01((np.abs(shed) - 0.2) / 0.6)) * (shed > 0) * (Xe < LY.SHED["x0"] + 0.5) * 0.8)   # behind the shed
    m = np.stack([R, G, B, A], -1)
    Image.fromarray((np.clip(m, 0, 1) * 255 + 0.5).astype(np.uint8), "RGBA").save(OUT + "/envmask.png")


env_mask()
if not os.path.exists(OUT + "/canopy.png"):
    Image.fromarray(np.zeros((1024, 1024), np.uint8), "L").save(OUT + "/canopy.png")   # prep_veg.py writes the real one
