# before / after side-by-sides for the hero stills: ~/ai-video/venv/bin/python sbs_hero.py [glob filter]
# pairs ue_shots/hero/before_<name>.png with after_<name>.png -> ue_shots/hero/ba/ba_<name>.jpg (+ crops of the centre)
import glob, os, sys
from PIL import Image, ImageDraw
D = "/mnt/c/Users/confido_employee/ue_shots/hero"
os.makedirs(D + "/ba", exist_ok=True)
flt = sys.argv[1] if len(sys.argv) > 1 else ""
for a in sorted(glob.glob(D + "/after_*.png")):
    name = os.path.basename(a)[6:-4]
    if flt and flt not in name:
        continue
    b = D + "/before_" + name + ".png"
    if not os.path.exists(b):
        continue
    ia, ib = Image.open(a).convert("RGB"), Image.open(b).convert("RGB")
    w, h = 960, int(960 * ia.size[1] / ia.size[0])
    W = Image.new("RGB", (w * 2 + 8, h + 24), (18, 18, 18))
    W.paste(ib.resize((w, h), Image.LANCZOS), (0, 24)); W.paste(ia.resize((w, h), Image.LANCZOS), (w + 8, 24))
    d = ImageDraw.Draw(W)
    d.text((8, 6), "BEFORE (round-2 import)  " + name, fill=(255, 210, 120))
    d.text((w + 16, 6), "AFTER (hero round 3)  " + name, fill=(140, 255, 140))
    W.save(D + "/ba/ba_" + name + ".jpg", quality=90)
    print("wrote ba_" + name)
