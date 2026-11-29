# before/after side-by-sides: python sbs.py out.jpg "label A" a.png "label B" b.png
import sys
from PIL import Image, ImageDraw
out = sys.argv[1]
pairs = list(zip(sys.argv[2::2], sys.argv[3::2]))
ims = [Image.open(p).convert("RGB").resize((960, 540)) for _, p in pairs]
W = Image.new("RGB", (960 * len(ims), 560), (20, 20, 20))
d = ImageDraw.Draw(W)
for i, ((lab, _), im) in enumerate(zip(pairs, ims)):
    W.paste(im, (960 * i, 20))
    d.text((960 * i + 8, 4), lab, fill=(255, 220, 120))
W.save(out, quality=88)
print("wrote", out)
