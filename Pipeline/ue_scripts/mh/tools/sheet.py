# W9 MHGEN: contact sheet from PNGs with captions.  python sheet.py <out.jpg> <cols> <img[:caption]>... [--h 360]
import sys
from PIL import Image, ImageDraw, ImageFont
a = sys.argv[1:]
H = 360
if "--h" in a:
    i = a.index("--h"); H = int(a[i + 1]); del a[i:i + 2]
out, cols, items = a[0], int(a[1]), a[2:]
ims = []
for it in items:
    p, _, cap = it.partition(":")
    try:
        im = Image.open(p).convert("RGB")
    except Exception:
        im = Image.new("RGB", (H, H), (40, 0, 0)); cap = (cap or p) + " (missing)"
    w = int(im.width * H / im.height); im = im.resize((w, H))
    d = ImageDraw.Draw(im); d.rectangle([0, H - 22, w, H], fill=(0, 0, 0)); d.text((6, H - 19), cap or p.split("/")[-1], fill=(255, 255, 255))
    ims.append(im)
rows = [ims[i:i + cols] for i in range(0, len(ims), cols)]
W = max(sum(x.width for x in r) for r in rows)
sheet = Image.new("RGB", (W, H * len(rows)), (20, 20, 20))
for ri, r in enumerate(rows):
    x = 0
    for im in r:
        sheet.paste(im, (x, ri * H)); x += im.width
sheet.save(out, quality=90)
print("sheet", out, sheet.size)
