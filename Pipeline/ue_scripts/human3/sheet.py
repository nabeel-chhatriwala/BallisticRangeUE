# W8 FACE: contact sheet  python3 sheet.py <out.jpg> <cols> <label=path> ...   (PNG/JPG inputs, labels drawn on top)
import sys
from PIL import Image, ImageDraw
out, cols = sys.argv[1], int(sys.argv[2])
items = [a.split("=", 1) for a in sys.argv[3:]]
ims = [(l, Image.open(p).convert("RGB")) for l, p in items]
w = max(i.width for _, i in ims); h = max(i.height for _, i in ims)
sc = min(1.0, 2400.0 / (w * cols))
tw, th = int(w * sc), int(h * sc)
rows = (len(ims) + cols - 1) // cols
S = Image.new("RGB", (tw * cols, th * rows), (20, 20, 20))
d = ImageDraw.Draw(S)
for k, (l, im) in enumerate(ims):
    x, y = (k % cols) * tw, (k // cols) * th
    S.paste(im.resize((tw, th)), (x, y))
    d.rectangle([x, y, x + 8 * len(l) + 8, y + 16], fill=(0, 0, 0))
    d.text((x + 4, y + 2), l, fill=(255, 255, 0))
S.save(out, quality=88)
print(out, S.size)
