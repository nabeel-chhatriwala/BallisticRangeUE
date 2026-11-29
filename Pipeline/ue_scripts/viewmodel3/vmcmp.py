"""HC-VIEWMODEL comparison tools (run with ~/ai-video/venv/bin/python -I).
  vmcmp.py crop <ours.png...>          crop metrics: lower-right 45 % of the frame vs the same crop of the CoD key frame
  vmcmp.py sbs <out.jpg> <ours.png>    side-by-side: CoD full | ours full / CoD crop | ours crop (1920 wide)
  vmcmp.py sheet <out.jpg> <cols> <png...>   labelled contact sheet (each tile 640 wide)
Crop metrics: luma p5/p50/p95, local_contrast, edge_density, spec (fraction of crop pixels with luma > 0.75 AND
local peak: >0.25 above the 9x9 mean -> crisp specular glints / edge highlights), vm_cover (fraction of crop pixels
inside the viewmodel mask when a mask is given; n/a here). Distance = mean |log ratio| over the metrics (0 = same).
"""
import sys, os, json, numpy as np
from PIL import Image, ImageDraw, ImageFont
sys.path.insert(0, "/mnt/c/Users/confido_employee/ue_scripts/hillclimb")
from metrics import metrics
REF = "/mnt/c/Users/confido_employee/ue_refs/cod/particle-lighting-001-ultra.jpg"
CROP = (0.55, 0.55)   # lower-right 45 %: x >= 0.55 W, y >= 0.55 H


def load(p, w=1920):
    im = Image.open(p).convert("RGB")
    return im.resize((w, int(im.size[1] * w / im.size[0])), Image.LANCZOS)


def crop(im):
    w, h = im.size
    return im.crop((int(CROP[0] * w), int(CROP[1] * h), w, h))


def cm(im):
    a = np.asarray(im, dtype=np.float32) / 255.0
    L = 0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2]
    m = metrics(a)
    from numpy.lib.stride_tricks import sliding_window_view
    pad = np.pad(L, 4, mode="edge")
    mean9 = sliding_window_view(pad, (9, 9)).mean(axis=(2, 3))
    spec = ((L > 0.75) & (L - mean9 > 0.25)).mean()
    hi = (L > 0.6).mean()
    return {"p5": m["luma_p5"], "p50": m["luma_p50"], "p95": m["luma_p95"], "mean": m["luma_mean"],
            "lc": m["local_contrast"], "edge": m["edge_density"], "spec": float(spec), "hi": float(hi),
            "sat": m["sat_hsv_mean"], "warm": m["warmth"]}


_ref = None


def refm():
    global _ref
    if _ref is None:
        _ref = cm(crop(load(REF)))
    return _ref


def dist(m, r):
    ks = ["p5", "p50", "p95", "lc", "edge", "spec"]
    return float(np.mean([abs(np.log((m[k] + 1e-3) / (r[k] + 1e-3))) for k in ks]))


def font(sz):
    for f in ("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/mnt/c/Windows/Fonts/arialbd.ttf"):
        if os.path.exists(f):
            return ImageFont.truetype(f, sz)
    return ImageFont.load_default()


def label(im, txt, sz=22):
    d = ImageDraw.Draw(im)
    d.rectangle((0, 0, im.size[0], sz + 8), fill=(0, 0, 0))
    d.text((6, 3), txt, fill=(255, 220, 120), font=font(sz))
    return im


def fmt(m):
    return " ".join("%s %.3f" % (k, v) for k, v in m.items())


if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "crop":
        r = refm()
        print("%-44s %s" % ("CoD particle-lighting-001", fmt(r)))
        for p in sys.argv[2:]:
            m = cm(crop(load(p)))
            print("%-44s %s | dist %.3f" % (os.path.basename(p)[:44], fmt(m), dist(m, r)))
    elif cmd == "sbs":
        out, ours = sys.argv[2], sys.argv[3]
        a, b = load(REF, 960), load(ours, 960)
        ca, cb = crop(load(REF)), crop(load(ours))
        ca = ca.resize((960, int(ca.size[1] * 960 / ca.size[0])))
        cb = cb.resize((960, int(cb.size[1] * 960 / cb.size[0])))
        H = a.size[1] + ca.size[1]
        s = Image.new("RGB", (1920, H))
        s.paste(label(a, "CoD MW2019 (ref)"), (0, 0)); s.paste(label(b, os.path.basename(ours)), (960, 0))
        s.paste(label(ca, "ref lower-right 45%"), (0, a.size[1])); s.paste(label(cb, "ours lower-right 45%"), (960, a.size[1]))
        s.save(out, quality=90)
        print(out)
    elif cmd == "sheet":
        out, cols, files = sys.argv[2], int(sys.argv[3]), sys.argv[4:]
        tiles = [label(load(f, 640), os.path.basename(f)[:60], 16) for f in files]
        th = max(t.size[1] for t in tiles)
        rows = (len(tiles) + cols - 1) // cols
        s = Image.new("RGB", (640 * cols, th * rows))
        for i, t in enumerate(tiles):
            s.paste(t, ((i % cols) * 640, (i // cols) * th))
        s.save(out, quality=88)
        print(out)
