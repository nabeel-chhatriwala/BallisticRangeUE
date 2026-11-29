# before / after rows of centre crops: beforeafter.py <beforeTag> <afterTag> <scene_tod> <out.jpg>
import os, sys
from PIL import Image, ImageDraw
b, a, key, out = sys.argv[1:5]
D = "/mnt/c/Users/confido_employee/ue_shots/vfx/"
frames = ["1_t005", "2_t025", "3_t070", "4_t200"]
w, h, S = 520, 292, 1
img = Image.new("RGB", (w * len(frames) + 70, (h + 4) * 2), (20, 20, 20))
dr = ImageDraw.Draw(img)
for r, tag in enumerate((b, a)):
    dr.text((4, r * (h + 4) + h // 2), "BEFORE" if r == 0 else "AFTER", fill=(255, 255, 0))
    for i, f in enumerate(frames):
        p = os.path.join(D, tag, "%s_%s.png" % (key, f))
        if not os.path.exists(p):
            continue
        im = Image.open(p).convert("RGB")
        cx, cy = im.width // 2, im.height // 2
        c = im.crop((cx - w // 2 - 60, cy - h // 2 - 40, cx + w // 2 - 60, cy + h // 2 - 40))
        img.paste(c, (70 + i * w, r * (h + 4)))
        dr.text((74 + i * w, r * (h + 4) + 2), f, fill=(255, 255, 0))
img.save(out, quality=88)
print(out)
