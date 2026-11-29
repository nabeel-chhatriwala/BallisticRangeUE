# W9 MHCLOTH: bake today's MI Tint / Recolor (LOOK formula: lerp(c * Tint, lum(c) * Tint * 2.2, Recolor), linear) into per-variant
# macro textures T_BRHC_<garment>_<variant>_C.png, so the shader only multiplies a Tint.  python -I tint_macros.py <garm dir>
import sys, os, json
import numpy as np
from PIL import Image
D = os.path.dirname(os.path.abspath(__file__)); G = sys.argv[1]
today = json.load(open(os.path.join(D, "dump_today.json"))); plan = json.load(open(os.path.join(D, "plan.json")))
s2l = lambda c: np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
l2s = lambda c: np.where(np.clip(c, 0, 1) <= 0.0031308, np.clip(c, 0, 1) * 12.92, 1.055 * np.clip(c, 0, 1) ** (1 / 2.4) - 0.055)
for v, slots in plan["variants"].items():
    for slot, spec in slots.items():
        mi = today["variants"].get(v, {}).get(slot, {}).get("mi", {})
        rec = (mi.get("scalars") or {}).get("Recolor", 0.0); tint = np.array((mi.get("vectors") or {}).get("Tint", [1, 1, 1, 1])[:3], np.float32)
        if rec <= 0 and np.allclose(tint, 1):
            continue
        g = spec["garment"]
        m = s2l(np.asarray(Image.open(os.path.join(G, "T_BRHC_%s_C.png" % g)).convert("RGB"), np.float32) / 255)
        lum = (m * np.array([0.3, 0.59, 0.11], np.float32)).sum(2, keepdims=True)
        out = (1 - rec) * m * tint + rec * lum * tint * 2.2
        Image.fromarray((l2s(out) * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(G, "T_BRHC_%s_%s_C.png" % (g, v)))
        print("MHCLOTH tinted macro", g, v, "recolor", rec, "tint", tint)
