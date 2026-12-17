# W14 ACADEMY: generated (fictional) textures -> data/tex/*.png   (~/ai-video/venv/bin/python -I gen_textures.py)
#   T_ACA_Numbers   1024^2 atlas, 4 x 7 cells (256 x 146): KD distances 100..800, pistol lines 3..25, shed points 1..11 (white board, black)
#   T_ACA_Honours   2048 x 1024 range-master's honour board ("Mendel's wall"), fictional names, gilt on dark stained timber
#   T_ACA_Flag_a/b/c  fictional flags (academy, region, service), 1024 x 683
#   T_ACA_Skid      1024^2 tyre-mark decal (alpha in A) for the driving pad skid circle
import json, math, os, random
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = HERE + "/data/tex"
os.makedirs(OUT, exist_ok=True)
FONTS = "/mnt/c/Windows/Fonts/"
rng = random.Random(14)

LABELS = [str(d) for d in (100, 200, 300, 400, 500, 600, 700, 800)] + [str(d) for d in (3, 5, 7, 10, 15, 25)] + [str(i) for i in (1, 2, 4, 6, 8, 9, 11)]
CW, CH, COLS, ROWS = 256, 146, 4, 7


def cell_uv(label):
    """(u0, v0, u1, v1) of a label's atlas cell (v down, glTF convention)"""
    i = LABELS.index(label)
    c, r = i % COLS, i // COLS
    return (c * CW / 1024.0, r * CH / 1024.0, (c + 1) * CW / 1024.0, (r + 1) * CH / 1024.0)


def numbers():
    im = Image.new("RGB", (1024, 1024), (235, 233, 225))
    d = ImageDraw.Draw(im)
    for lab in LABELS:
        u0, v0, u1, v1 = cell_uv(lab)
        x0, y0, x1, y1 = int(u0 * 1024), int(v0 * 1024), int(u1 * 1024), int(v1 * 1024)
        d.rectangle([x0, y0, x1 - 1, y1 - 1], fill=(236, 234, 226))
        d.rectangle([x0 + 3, y0 + 3, x1 - 4, y1 - 4], outline=(30, 30, 30), width=5)
        f = ImageFont.truetype(FONTS + "arialbd.ttf", 104 if len(lab) <= 2 else 96)
        tw = d.textlength(lab, font=f)
        d.text(((x0 + x1) / 2 - tw / 2, y0 + 16), lab, font=f, fill=(20, 20, 20))
    # weathering: faint grime
    a = np.asarray(im).astype(np.float32)
    n = np.asarray(Image.effect_noise((1024, 1024), 40).filter(ImageFilter.GaussianBlur(6))).astype(np.float32) / 255.0
    a *= (0.9 + 0.1 * n[..., None])
    Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).save(OUT + "/T_ACA_Numbers.png")
    json.dump({l: cell_uv(l) for l in LABELS}, open(OUT + "/numbers_uv.json", "w"))


SURN = ["MENDEL", "OKAFOR", "HALVORSEN", "BRANDT", "KOVAC", "LINDQVIST", "ADEYEMI", "VARGAS", "STRAND", "NOVAK", "MACREADY",
        "FISCHER", "DUNMORE", "ELLIS", "RAINE", "TOLLAND", "WEBERN", "ASHCROFT", "MORAU", "PELL", "KIRWAN", "SANDOVAL", "HOLT",
        "FENWICK", "QUILL", "BARRETT", "DOYLE", "MARSH", "LACHANCE", "IVERSEN"]


def honours():
    W, H = 2048, 1024
    base = np.zeros((H, W, 3), np.float32)
    # dark stained boards (horizontal planks with grain noise)
    y = np.arange(H)[:, None]; x = np.arange(W)[None, :]
    grain = np.sin(x / 9.0 + 3.0 * np.sin(y / 23.0) + (y // 128) * 1.7) * 0.5 + 0.5
    n = np.asarray(Image.effect_noise((W, H), 60).filter(ImageFilter.GaussianBlur(2))).astype(np.float32) / 255.0
    v = 0.22 + 0.06 * grain + 0.05 * n
    base[..., 0] = v * 0.95; base[..., 1] = v * 0.58; base[..., 2] = v * 0.34
    seams = (y % 128) < 3
    base[np.broadcast_to(seams, (H, W))] *= 0.45
    im = Image.fromarray((np.clip(base, 0, 1) * 255).astype(np.uint8))
    d = ImageDraw.Draw(im)
    gold = (214, 178, 96); gold_d = (150, 118, 52)
    d.rectangle([24, 24, W - 25, H - 25], outline=gold_d, width=10)
    d.rectangle([44, 44, W - 45, H - 45], outline=gold, width=3)
    ft = ImageFont.truetype(FONTS + "georgiab.ttf", 74)
    fs = ImageFont.truetype(FONTS + "georgia.ttf", 40)
    fn = ImageFont.truetype(FONTS + "georgia.ttf", 36)
    t = "RIDGELINE TRAINING CENTRE"
    d.text((W / 2 - d.textlength(t, font=ft) / 2, 70), t, font=ft, fill=gold)
    t2 = "PISTOL QUALIFICATION  —  HIGHEST POSSIBLE SCORE"
    d.text((W / 2 - d.textlength(t2, font=fs) / 2, 162), t2, font=fs, fill=gold)
    d.line([300, 225, W - 300, 225], fill=gold_d, width=3)
    names = list(SURN); rng.shuffle(names)
    names.remove("MENDEL")
    years = list(range(1986, 2026))
    cols = 3; per = 12
    entries = []
    for i, yr in enumerate(years[:cols * per]):
        nm = "MENDEL" if yr in (1987, 1988, 1991, 1994) else names[i % len(names)]
        ini = "ABCDEFGHJKLMNPRSTW"[(i * 7) % 18]
        entries.append("%d   %s. %s" % (yr, "R" if nm == "MENDEL" else ini, nm))
    for i, e in enumerate(entries):
        c, r = i // per, i % per
        d.text((120 + c * 640, 262 + r * 58), e, font=fn, fill=gold if "MENDEL" not in e else (236, 206, 128))
    im = im.filter(ImageFilter.GaussianBlur(0.6))
    im.save(OUT + "/T_ACA_Honours.png")


def flags():
    W, H = 1024, 683
    # a: academy - forest green, white chevron at the hoist, gold ring with a stylised pine
    im = Image.new("RGB", (W, H), (22, 74, 46)); d = ImageDraw.Draw(im)
    d.polygon([(0, 0), (360, H / 2), (0, H)], fill=(236, 236, 230))
    d.polygon([(0, 70), (270, H / 2), (0, H - 70)], fill=(22, 74, 46))
    cx, cy, r = 640, H / 2, 170
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=(212, 172, 60), width=26)
    d.polygon([(cx, cy - 110), (cx - 70, cy + 10), (cx - 30, cy + 10), (cx - 85, cy + 80), (cx + 85, cy + 80), (cx + 30, cy + 10),
               (cx + 70, cy + 10)], fill=(212, 172, 60))
    d.rectangle([cx - 12, cy + 80, cx + 12, cy + 120], fill=(212, 172, 60))
    im.save(OUT + "/T_ACA_Flag_a.png")
    # b: region - sky blue over white, a dark blue band and an 8-point star
    im = Image.new("RGB", (W, H), (240, 240, 236)); d = ImageDraw.Draw(im)
    d.rectangle([0, 0, W, H * 0.45], fill=(70, 130, 190))
    d.rectangle([0, H * 0.45, W, H * 0.55], fill=(24, 44, 96))
    cx, cy = 210, H * 0.225
    pts = []
    for k in range(16):
        rr = 78 if k % 2 == 0 else 34
        a = math.pi / 8 * k - math.pi / 2
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    d.polygon(pts, fill=(250, 250, 250))
    im.save(OUT + "/T_ACA_Flag_b.png")
    # c: service - maroon, gold border stripe, laurel-like ring of leaves
    im = Image.new("RGB", (W, H), (110, 20, 34)); d = ImageDraw.Draw(im)
    d.rectangle([0, H - 70, W, H - 40], fill=(214, 176, 70)); d.rectangle([0, 40, W, 70], fill=(214, 176, 70))
    cx, cy = W / 2, H / 2
    for k in range(18):
        a = math.pi * (0.15 + 0.7 * k / 17)
        for s in (-1, 1):
            x = cx + s * 150 * math.cos(a - math.pi / 2 + math.pi / 2) * 0 + s * 150 * math.sin(a)
            y = cy + 150 * math.cos(a)
            d.ellipse([x - 22, y - 11, x + 22, y + 11], fill=(214, 176, 70))
    d.ellipse([cx - 55, cy - 55, cx + 55, cy + 55], fill=(214, 176, 70))
    im.save(OUT + "/T_ACA_Flag_c.png")


def skid():
    N = 1024
    a = np.zeros((N, N), np.float32)
    yy, xx = np.mgrid[0:N, 0:N].astype(np.float32)
    cx = cy = N / 2
    rr = np.hypot(xx - cx, yy - cy) / (N / 2)
    ang = np.arctan2(yy - cy, xx - cx)
    for k in range(26):
        r0 = rng.uniform(0.55, 0.95); w = rng.uniform(0.008, 0.02); a0 = rng.uniform(0, 2 * math.pi); span = rng.uniform(1.0, 5.5)
        wob = r0 + 0.02 * np.sin(ang * rng.uniform(1, 3) + a0)
        da = np.mod(ang - a0, 2 * math.pi)
        m = (np.abs(rr - wob) < w) & (da < span)
        fade = np.clip(1.0 - da / span, 0, 1) ** 0.5
        a = np.maximum(a, m * fade * rng.uniform(0.35, 0.8))
    n = np.asarray(Image.effect_noise((N, N), 90)).astype(np.float32) / 255.0
    a *= (0.6 + 0.4 * n)
    a = np.asarray(Image.fromarray((a * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(1.2))).astype(np.float32) / 255.0
    rgba = np.zeros((N, N, 4), np.uint8)
    rgba[..., 0] = 18; rgba[..., 1] = 18; rgba[..., 2] = 20; rgba[..., 3] = (a * 255).astype(np.uint8)
    Image.fromarray(rgba, "RGBA").save(OUT + "/T_ACA_Skid.png")


numbers(); honours(); flags(); skid()
print("GEN_TEXTURES_DONE", sorted(os.listdir(OUT)))
