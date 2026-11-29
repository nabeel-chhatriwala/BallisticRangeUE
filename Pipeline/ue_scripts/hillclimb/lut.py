"""lut.py -- colour-grade LUT tool (HC_GRADE agent). ~/ai-video/venv/bin/python -I lut.py ...
UE colour grading LUT = 256x16 strip of 16 slices (16x16): x within slice = R, y = G, slice index = B, values in the tonemapped
(display-gamma) space. The grade is a parametric function of sRGB colour, defined in a JSON spec so it is re-runnable:
  {"sat": 0.85, "sat_hi": 0.9, "sat_lo": 0.8, "lift": 0.03, "gamma": 1.0, "gain": 1.0, "toe": 0.0,
   "warm_hi": [r,g,b mult at highlights], "warm_lo": [r,g,b add at shadows], "green_desat": 0.3, "hue_shift_green": 0.0,
   "sky_desat": 0.3}
  lut.py make <spec.json> <out.png>                     write the 256x16 LUT PNG
  lut.py apply <spec.json> <in.png> <out.png>           preview: apply the grade to a still (exact function, not LUT-sampled)
  lut.py applylut <lut.png> <in.png> <out.png>          apply a LUT PNG with trilinear interpolation (what UE does)
"""
import json, sys
import numpy as np
from PIL import Image

N = 16


def luma(c):
    return 0.2126 * c[..., 0] + 0.7152 * c[..., 1] + 0.0722 * c[..., 2]


def smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1); return t * t * (3 - 2 * t)


def grade(c, s):
    """c: (...,3) sRGB 0..1 -> graded sRGB 0..1"""
    c = np.clip(c.astype(np.float64), 0, 1)
    # -- tonal: lift / toe / gamma / gain (on all channels, in display space)
    lift = s.get('lift', 0.0); gain = s.get('gain', 1.0); gam = s.get('gamma', 1.0)
    c = c ** (1.0 / gam) if gam != 1.0 else c
    toe = s.get('toe', 0.0)          # >0 lifts deep shadows smoothly (x + toe*(1-x)^4*x-ish)
    if toe:
        c = c + toe * c * (1 - c) ** 3
    c = lift + (gain - lift) * c
    Y = luma(c)[..., None]
    # -- hue-selective: greens -> olive/desat, blues (sky) -> desat
    r, g, b = c[..., 0], c[..., 1], c[..., 2]
    mx = c.max(-1); mn = c.min(-1); chroma = mx - mn
    greenish = np.clip((g - np.maximum(r, b)) / (chroma + 1e-4), 0, 1) * smooth(0.0, 0.08, chroma)
    blueish = np.clip((b - np.maximum(r, g)) / (chroma + 1e-4), 0, 1) * smooth(0.0, 0.08, chroma)
    if s.get('hue_shift_green', 0.0):  # push green towards yellow-olive: add some red where green dominates
        k = s['hue_shift_green'] * greenish
        c = c + np.stack([k * (g - r), np.zeros_like(k), -0.3 * k * (g - b)], -1) * 1.0
    gd = s.get('green_desat', 0.0); bd = s.get('sky_desat', 0.0)
    Y = luma(c)[..., None]
    w = 1.0 - (gd * greenish + bd * blueish)[..., None]
    c = Y + (c - Y) * w
    # -- global saturation by tonal range
    Yl = luma(c)
    sat = s.get('sat', 1.0)
    sl = s.get('sat_lo', sat); sm = sat; sh = s.get('sat_hi', sat)
    wlo = 1 - smooth(0.0, 0.35, Yl); whi = smooth(0.5, 0.95, Yl); wmid = 1 - wlo - whi
    satk = (sl * wlo + sm * np.clip(wmid, 0, 1) + sh * whi)[..., None]
    Y = Yl[..., None]
    c = Y + (c - Y) * satk
    # -- split tone: warm highlights (multiplicative), shadow tint (additive, fades out by mid-grey)
    if 'warm_hi' in s:
        k = smooth(0.35, 0.9, Yl)[..., None]
        c = c * (1 + (np.array(s['warm_hi']) - 1) * k)
    if 'warm_lo' in s:
        k = (1 - smooth(0.0, 0.4, Yl))[..., None]
        c = c + np.array(s['warm_lo']) * k
    if 'warm_mid' in s:
        c = c * np.array(s['warm_mid'])
    return np.clip(c, 0, 1)


def make(spec, out):
    v = np.arange(N) / (N - 1)
    img = np.zeros((N, N * N, 3))
    for bi in range(N):
        R, G = np.meshgrid(v, v)          # x = R, y = G
        c = np.stack([R, G, np.full_like(R, v[bi])], -1)
        img[:, bi * N:(bi + 1) * N] = grade(c, spec)
    Image.fromarray((img * 255 + 0.5).astype(np.uint8)).save(out)


def applylut(lutp, inp, outp):
    L = np.asarray(Image.open(lutp).convert('RGB'), dtype=np.float64) / 255.0
    cube = np.stack([L[:, b * N:(b + 1) * N] for b in range(N)], 0)   # [b, g, r, 3]
    a = np.asarray(Image.open(inp).convert('RGB'), dtype=np.float64) / 255.0
    x = a * (N - 1); i0 = np.floor(x).astype(int).clip(0, N - 2); f = x - i0
    out = np.zeros_like(a)
    for db in (0, 1):
        for dg in (0, 1):
            for dr in (0, 1):
                w = (f[..., 2] if db else 1 - f[..., 2]) * (f[..., 1] if dg else 1 - f[..., 1]) * (f[..., 0] if dr else 1 - f[..., 0])
                out += w[..., None] * cube[i0[..., 2] + db, i0[..., 1] + dg, i0[..., 0] + dr]
    Image.fromarray((out.clip(0, 1) * 255 + 0.5).astype(np.uint8)).save(outp)


if __name__ == '__main__':
    a = sys.argv[1:]
    spec = json.load(open(a[1])) if a[0] in ('make', 'apply') else None
    if a[0] == 'make':
        make(spec, a[2])
    elif a[0] == 'apply':
        im = np.asarray(Image.open(a[2]).convert('RGB'), dtype=np.float64) / 255.0
        Image.fromarray((grade(im, spec) * 255 + 0.5).astype(np.uint8)).save(a[3])
    elif a[0] == 'applylut':
        applylut(a[1], a[2], a[3])
