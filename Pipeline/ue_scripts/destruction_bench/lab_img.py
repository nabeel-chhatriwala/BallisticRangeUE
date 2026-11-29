#!/usr/bin/env python3
"""Still comparison for the Lumen A/B (agent QA): numbers + a viewing sheet per pair.
usage: lab_img.py <out_dir> <name>=<a.png>,<b.png> ...
  per pair: mean |a-b| (0-255 luma), PSNR (dB), % pixels with |luma diff| > 8, mean luma a / b (%); writes
  <out_dir>/<name>_sheet.jpg = a | b | 8x diff (half size), and <out_dir>/<name>_crop.jpg = the 640x360 region with the biggest diff, a | b."""
import os
import sys

import numpy as np
from PIL import Image


def luma(im):
    a = np.asarray(im.convert("RGB"), dtype=np.float32)
    return 0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2]


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    print("%-22s %8s %7s %8s %8s %8s" % ("pair", "mean|d|", "PSNR", ">8 lvl%", "luma a%", "luma b%"))
    for arg in sys.argv[2:]:
        name, files = arg.split("=", 1)
        fa, fb = files.split(",")
        A, Bm = Image.open(fa).convert("RGB"), Image.open(fb).convert("RGB")
        if A.size != Bm.size:
            Bm = Bm.resize(A.size)
        la, lb = luma(A), luma(Bm)
        d = np.abs(la - lb)
        mse = float(np.mean((np.asarray(A, np.float32) - np.asarray(Bm, np.float32)) ** 2))
        psnr = 99.0 if mse <= 1e-9 else 10 * np.log10(255.0 ** 2 / mse)
        print("%-22s %8.2f %7.1f %8.2f %8.1f %8.1f" % (name, d.mean(), psnr, 100.0 * (d > 8).mean(), la.mean() / 2.55, lb.mean() / 2.55))
        w, h = A.size
        diff = Image.fromarray(np.clip(d * 8, 0, 255).astype(np.uint8)).convert("RGB")
        sheet = Image.new("RGB", (w * 3 // 2, h // 2))
        for i, im in enumerate((A, Bm, diff)):
            sheet.paste(im.resize((w // 2, h // 2)), (i * w // 2, 0))
        sheet.save(os.path.join(out, name + "_sheet.jpg"), quality=88)
        # crop with the biggest summed diff (640x360 blocks on a 160 px grid)
        cw, ch = 640, 360
        best, bx, by = -1, 0, 0
        for y in range(0, h - ch + 1, 120):
            for x in range(0, w - cw + 1, 160):
                s = float(d[y:y + ch, x:x + cw].sum())
                if s > best:
                    best, bx, by = s, x, y
        crop = Image.new("RGB", (cw * 2, ch))
        crop.paste(A.crop((bx, by, bx + cw, by + ch)), (0, 0))
        crop.paste(Bm.crop((bx, by, bx + cw, by + ch)), (cw, 0))
        crop.save(os.path.join(out, name + "_crop.jpg"), quality=90)


if __name__ == "__main__":
    main()
