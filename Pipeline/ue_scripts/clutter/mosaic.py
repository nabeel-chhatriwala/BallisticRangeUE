"""side-by-side boards: mosaic.py <tag> [before_tag] -> ue_shots/hc_clutter/board_<tag>.jpg
rows: CoD reference | ours before | ours after (cropped/rescaled to 16:9 960x540 each)"""
import sys
from PIL import Image, ImageDraw
SH = "/mnt/c/Users/confido_employee/ue_shots/hc_clutter"
REF = "/mnt/c/Users/confido_employee/ue_refs/cod"
tag = sys.argv[1]; bt = sys.argv[2] if len(sys.argv) > 2 else "_i00"
pairs = [("tessellation-001-all", "backstop"), ("shadow-map-resolution-002-extra", "hip"), ("shadow-map-resolution-001-extra", "gravel"),
         ("ambient-occlusion-001-both", "yard"), ("anti-aliasing-002-filmic-smaa-t2x", "shed_rear"), ("ambient-occlusion-002-both", "berm_foot")]
W, H = 640, 360
out = Image.new("RGB", (W * 3 + 16, (H + 4) * len(pairs)), (20, 20, 20))
d = ImageDraw.Draw(out)
for r, (ref, view) in enumerate(pairs):
    for c, p in enumerate(("%s/%s.jpg" % (REF, ref), "%s/%s%s.png" % (SH, view, bt), "%s/%s%s.png" % (SH, view, tag))):
        try:
            im = Image.open(p).convert("RGB").resize((W, H), Image.LANCZOS)
        except Exception:
            continue
        out.paste(im, (c * (W + 8), r * (H + 4)))
        d.text((c * (W + 8) + 8, r * (H + 4) + 6), ["CoD MW2019 " + ref, "ours " + view + bt, "ours " + view + tag][c], fill=(255, 255, 0))
out.save("%s/board%s.jpg" % (SH, tag), quality=88)
print("%s/board%s.jpg" % (SH, tag))
