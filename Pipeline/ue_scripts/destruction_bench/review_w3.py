#!/usr/bin/env python3
"""Wave-3 realism review sheets (agent QA): recursive breaking generations, terrain craters, coverage cases, next to real
reference photographs.

usage: ~/ai-video/venv/bin/python -I review_w3.py <bench run dir> [--out <dir>]
Reads the stills of a bench run with the wave-3 sets (bench.sh <tag> --set rec,ter,cov --stills 1):
  <NN>_<rec case>_0before / _gNN (after generation NN, framed on the shot piece) / _9after
  <NN>_<ter case>_0before / _rNNN / _9after,  <NN>_<cov case>_0before / _9after / _9late
and bench_summary.json (w3 rows: gun, piece size, outcome per generation) for the captions.
References: ~/.cache/ue_destruction/wave3/qa/refs/<mat>/ and ~/.cache/ue_destruction/wave2/qa/refs/<mat>/ (+ .json licence).
Writes <out>/W3_<case>.jpg (default out: ~/.cache/ue_destruction/wave3/qa/review/<run tag>/).
"""
import glob
import json
import os
import sys

from PIL import Image, ImageDraw, ImageFont

REFS = [os.path.expanduser("~/.cache/ue_destruction/wave3/qa/refs"), os.path.expanduser("~/.cache/ue_destruction/wave2/qa/refs")]
CASE_REFS = {
    "rec_melon": ["melon"], "rec_cinder": ["cinder_block", "concrete"], "rec_pine": ["wood_pine"], "rec_glass": ["glass"], "rec_drum": ["sheet_steel"],
    "ter_ground": ["soil"], "ter_berm": ["soil"], "cov_tree": ["tree"], "cov_plate": ["ar500"], "cov_wire": ["chainlink", "fence"], "cov_shed": ["sheet_steel"],
    "sus_mixed": [], "soak": [],
}
TW, TH = 480, 270


def font(sz):
    for f in ("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/mnt/c/Windows/Fonts/arial.ttf"):
        if os.path.exists(f):
            return ImageFont.truetype(f, sz)
    return ImageFont.load_default()


def thumb(path, w=TW, h=TH):
    im = Image.open(path).convert("RGB")
    im.thumbnail((w, h))
    canvas = Image.new("RGB", (w, h), (16, 16, 16))
    canvas.paste(im, ((w - im.width) // 2, (h - im.height) // 2))
    return canvas


def refs_for(case):
    out = []
    for m in CASE_REFS.get(case, []):
        for root in REFS:
            for f in sorted(glob.glob(os.path.join(root, m, "*.jpg")) + glob.glob(os.path.join(root, m, "*.png"))):
                meta = {}
                j = f.rsplit(".", 1)[0] + ".json"
                if os.path.exists(j):
                    try:
                        meta = json.load(open(j))
                    except ValueError:
                        pass
                out.append((f, meta))
    return out[:6]


def main():
    run = sys.argv[1].rstrip("/")
    tag = os.path.basename(run)
    out = os.path.expanduser("~/.cache/ue_destruction/wave3/qa/review/%s" % tag)
    if "--out" in sys.argv:
        out = sys.argv[sys.argv.index("--out") + 1]
    os.makedirs(out, exist_ok=True)
    summ = {}
    sp = os.path.join(run, "bench_summary.json")
    if os.path.exists(sp):
        summ = json.load(open(sp))
    w3 = summ.get("w3") or {}
    rows_by_case = {r["name"]: r for k in ("recursion", "terrain", "coverage", "sustained", "soak") for r in w3.get(k, [])}
    f_s, f_m = font(15), font(13)
    made = []
    cases = sorted(set(os.path.basename(f)[3:].rsplit("_", 1)[0] for f in glob.glob(os.path.join(run, "[0-9][0-9]_*_*.jpg")) + glob.glob(os.path.join(run, "[0-9][0-9]_*_*.png"))))
    for case in sorted(CASE_REFS):
        fs = sorted(glob.glob(os.path.join(run, "[0-9][0-9]_%s_*.jpg" % case)) + glob.glob(os.path.join(run, "[0-9][0-9]_%s_*.png" % case)))
        if not fs:
            continue
        def order(f):
            b = os.path.basename(f).rsplit(".", 1)[0].split("_%s_" % case, 1)[-1]
            return (0 if b == "0before" else 2 if b.startswith("9") else 1, b)
        fs.sort(key=order)
        info = rows_by_case.get(case, {})
        gen_rows = {r["gen"]: r for r in info.get("rows", [])}
        tiles = []
        for f in fs[:24]:
            b = os.path.basename(f).rsplit(".", 1)[0].split("_%s_" % case, 1)[-1]
            cap = b
            if b.startswith("g") and b[1:].isdigit():
                r = gen_rows.get(int(b[1:]))
                if r:
                    cap = "gen %d %s: r %.1f cm %s tris -> %s" % (r["gen"], r["gun"], r["r"] or 0, r["tris"], r["outcome"] or "?")
            tiles.append((f, cap))
        refs = refs_for(case)
        cols = 4
        rows = (len(tiles) + cols - 1) // cols
        head = 34
        W = cols * TW + (TW if refs else 0)
        H = head + max(rows * (TH + 20), len(refs) * (TH + 34) if refs else 0)
        sheet = Image.new("RGB", (W, H), (28, 28, 28))
        d = ImageDraw.Draw(sheet)
        title = "%s  (%s)" % (case, tag)
        if info.get("kind") == "recursion":
            title += "  %s  depth %s/%s  promoteCm %s" % ("PASS" if info.get("pass") else "FAIL", info.get("depth"), info.get("need_depth"), info.get("promoteCm"))
        elif info.get("kind") == "terrain":
            title += "  crater %s cm" % info.get("crater_depth_cm")
        d.text((8, 8), title, fill=(235, 235, 235), font=f_s)
        for i, (f, cap) in enumerate(tiles):
            x, y = (i % cols) * TW, head + (i // cols) * (TH + 20)
            sheet.paste(thumb(f), (x, y))
            d.text((x + 4, y + TH + 2), cap[:70], fill=(220, 220, 160), font=f_m)
        if refs:
            x = cols * TW
            d.text((x + 6, 8), "REFERENCE (real photographs)", fill=(160, 220, 160), font=f_s)
            for j, (f, meta) in enumerate(refs):
                y = head + j * (TH + 34)
                sheet.paste(thumb(f), (x, y))
                lic = "%s | %s" % (meta.get("note", "")[:48], meta.get("lic", ""))
                d.text((x + 4, y + TH + 2), lic, fill=(160, 200, 160), font=f_m)
                d.text((x + 4, y + TH + 17), (meta.get("page") or "")[-60:], fill=(120, 150, 120), font=f_m)
        p = os.path.join(out, "W3_%s.jpg" % case)
        sheet.save(p, quality=86)
        made.append(p)
    for p in made:
        print(p)


if __name__ == "__main__":
    main()
