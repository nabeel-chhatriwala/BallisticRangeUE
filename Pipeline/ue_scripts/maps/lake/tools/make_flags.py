# W14 LAKE: fictional lido / spa flags (Elstrand lido): 512x341 PNGs, u = 0 at the hoist (image x), symmetric in v.
import os, sys, math
from PIL import Image, ImageDraw
OUT = sys.argv[1]
W, H = 768, 512
BLUE = (22, 66, 140); WHITE = (238, 238, 232); YEL = (238, 190, 30); NAVY = (14, 34, 78)


def wave(d, y0, amp, col, w=26):
    pts = [(x, y0 + amp * math.sin(x / W * 2 * math.pi * 1.5)) for x in range(0, W + 1, 8)]
    d.line(pts, fill=col, width=w)


def blue():
    im = Image.new("RGB", (W, H), BLUE); d = ImageDraw.Draw(im)
    wave(d, H * 0.42, 22, WHITE); wave(d, H * 0.58, 22, WHITE)
    return im


def white():
    im = Image.new("RGB", (W, H), WHITE); d = ImageDraw.Draw(im)
    d.rectangle([0, 0, 90, H], fill=BLUE)                       # hoist band
    cx, cy, r = W * 0.56, H * 0.5, H * 0.27
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=BLUE, width=22)
    d.polygon([(cx - r * 0.55, cy + r * 0.35), (cx, cy - r * 0.55), (cx + r * 0.55, cy + r * 0.35)], fill=BLUE)  # a sail
    return im


def yellow():
    im = Image.new("RGB", (W, H), YEL); d = ImageDraw.Draw(im)
    d.rectangle([0, H * 0.4, W, H * 0.6], fill=NAVY)
    d.rectangle([W * 0.22, 0, W * 0.32, H], fill=NAVY)
    return im


for n, f in (("blue", blue), ("white", white), ("yellow", yellow)):
    p = os.path.join(OUT, "T_Lake_Flag_%s.png" % n)
    f().save(p); print(p)
