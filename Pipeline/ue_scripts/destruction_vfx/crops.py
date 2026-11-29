# crops of the image centre (the impact) for a scene row: crops.py <tag> <scene_tod> [w h] -> CROP_<scene_tod>.jpg
import glob, os, sys
from PIL import Image, ImageDraw
tag, key = sys.argv[1], sys.argv[2]
w = int(sys.argv[3]) if len(sys.argv) > 3 else 440
h = int(sys.argv[4]) if len(sys.argv) > 4 else 248
d = "/mnt/c/Users/confido_employee/ue_shots/vfx/" + tag
fs = sorted(glob.glob(os.path.join(d, key + "_*.png")))
S = 2
out = Image.new("RGB", (w * S * min(3, len(fs)), (h * S + 16) * ((len(fs) + 2) // 3)), (20, 20, 20))
dr = ImageDraw.Draw(out)
for i, f in enumerate(fs):
    im = Image.open(f).convert("RGB")
    cx, cy = im.width // 2, im.height // 2
    c = im.crop((cx - w // 2, cy - h // 2, cx + w // 2, cy + h // 2)).resize((w * S, h * S), Image.LANCZOS)
    x, y = (i % 3) * w * S, (i // 3) * (h * S + 16)
    out.paste(c, (x, y + 16))
    dr.text((x + 4, y + 2), os.path.basename(f)[:-4], fill=(255, 255, 0))
out.save(os.path.join(d, "CROP_%s.jpg" % key), quality=88)
print(os.path.join(d, "CROP_%s.jpg" % key))
