# contact sheet: python sheet.py out.png cols img1 img2 ... (labels drawn)
import sys
from PIL import Image, ImageDraw
out, cols, files = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
ims = [Image.open(f).convert('RGB') for f in files]
W, H = ims[0].size
rows = (len(ims) + cols - 1) // cols
o = Image.new('RGB', (W * cols, H * rows))
for i, (f, im) in enumerate(zip(files, ims)):
    im = im.resize((W, H)); d = ImageDraw.Draw(im); d.rectangle((0, 0, 8 * len(f.split('/')[-1]) + 10, 16), fill=(0, 0, 0)); d.text((4, 2), f.split('/')[-1], fill=(255, 255, 0))
    o.paste(im, ((i % cols) * W, (i // cols) * H))
s = min(1.0, 1800.0 / o.size[0])
o.resize((int(o.size[0] * s), int(o.size[1] * s))).save(out)
