# mosaic.py out.jpg w h img1 img2 ... (grid 2 columns, each scaled to w x h); labels = file stems
import sys
from PIL import Image, ImageDraw
out, w, h = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]); ims = sys.argv[4:]
cols = 2 if len(ims) > 1 else 1; rows = (len(ims) + cols - 1) // cols
M = Image.new('RGB', (cols * w, rows * h))
for i, p in enumerate(ims):
    try: im = Image.open(p).convert('RGB').resize((w, h), Image.LANCZOS)
    except Exception: continue
    d = ImageDraw.Draw(im); d.text((6, 4), p.split('/')[-1], fill=(255, 255, 0))
    M.paste(im, ((i % cols) * w, (i // cols) * h))
M.save(out, quality=90)
