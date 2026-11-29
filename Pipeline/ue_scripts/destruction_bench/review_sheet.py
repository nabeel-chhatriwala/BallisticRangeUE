#!/usr/bin/env python3
"""Realism review sheets (agent QA): our bench close-ups next to real reference photographs, one sheet per material.

usage: ~/ai-video/venv/bin/python -I review_sheet.py <bench run dir> [--refs ~/.cache/ue_destruction/wave2/qa/refs] [--out <dir>] [--only wood,glass]
Needs a bench run with -BRBenchStills=2 (bench.sh <tag> --stills 2): files <NN>_<case>_c_<group>_<gun>_<entry|exit>.png,
<NN>_<case>_0before.png, <NN>_<case>_9after.png. References: <refs>/<material>/*.jpg|png (+ same-name .json with source / licence).
Writes <out>/REVIEW_<material>.jpg (default out: ~/.cache/ue_destruction/wave2/qa/review/<run tag>/) and prints the paths.
"""
import glob
import json
import os
import sys

from PIL import Image, ImageDraw, ImageFont

MATERIALS = [
    # material key, reference folder(s), bench cases (first = primary)
    ("wood_pine", ["wood_pine", "wood"], ["sp_pine_plank", "sp_pine_crate", "lv_notice_board", "lv_pallet", "lv_military_crate", "stress_post_stand"]),
    ("plywood", ["plywood"], ["sp_plywood"]),
    ("concrete", ["concrete"], ["sp_concrete_barrier", "lv_jersey_barrier", "lv_road_barrier"]),
    ("cinder_block", ["cinder_block"], ["sp_cinder_block"]),
    ("brick", ["brick"], ["sp_brick"]),
    ("sheet_steel", ["sheet_steel", "sheet_metal"], ["sp_sheet_panel", "sp_steel_drum", "lv_shed_wall", "lv_ammo_can"]),
    ("ar500", ["ar500", "steel_plate"], ["sp_ar500_plate", "lv_steel_stand"]),
    ("glass", ["glass_tempered", "glass_float", "glass"], ["sp_glass_pane", "sp_glass_bottle", "lv_fluorescent"]),
    ("ceramic", ["ceramic"], ["sp_ceramic_tile"]),
    ("plastic", ["plastic"], ["sp_hdpe_can"]),
    ("tyre", ["tyre", "rubber"], ["sp_rubber_tyre", "lv_tyre"]),
    ("sandbag", ["sandbag"], ["sp_sandbag", "lv_sandbag"]),
    ("stone", ["stone"], ["sp_stone", "lv_rock"]),
    ("tree", ["tree"], ["sp_tree_trunk"]),
    ("soil", ["soil"], ["sp_soil"]),
    ("flagpole", ["flagpole"], ["lv_flagpoles"]),
    ("blast", ["blast"], ["blast_cluster", "blast_shed"]),
]
GUN_ORDER = ["p17", "ar15", "m700", "m82"]


def font(sz):
    for f in ("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/mnt/c/Windows/Fonts/arial.ttf"):
        if os.path.exists(f):
            return ImageFont.truetype(f, sz)
    return ImageFont.load_default()


def stills_for(run, case):
    fs = sorted(glob.glob(os.path.join(run, "[0-9][0-9]_%s_*.png" % case)) + glob.glob(os.path.join(run, "[0-9][0-9]_%s_*.jpg" % case)))
    out = []
    before = [f for f in fs if f[:-4].endswith("_0before")]
    after = [f for f in fs if f[:-4].endswith("_9after")]
    close = [f for f in fs if "_c_" in os.path.basename(f)]

    def key(f):
        b = os.path.basename(f)
        g = next((i for i, x in enumerate(GUN_ORDER) if "_%s_" % x in b), 9)
        return (0 if "_single_" in b else 1, g, 0 if b[:-4].endswith("entry") else 1)
    close.sort(key=key)
    out += before[:1] + close + after[:1]
    return out


def main():
    args = sys.argv[1:]
    run = args[0].rstrip("/")
    refs = os.path.expanduser("~/.cache/ue_destruction/wave2/qa/refs")
    out = os.path.expanduser("~/.cache/ue_destruction/wave2/qa/review/%s" % os.path.basename(run))
    only = None
    i = 1
    while i < len(args):
        if args[i] == "--refs":
            refs = os.path.expanduser(args[i + 1]); i += 2
        elif args[i] == "--out":
            out = os.path.expanduser(args[i + 1]); i += 2
        elif args[i] == "--only":
            only = args[i + 1].split(","); i += 2
        else:
            i += 1
    os.makedirs(out, exist_ok=True)
    tw, th = 420, 236
    fb, fs_, fl = font(18), font(12), font(14)
    paths = []
    for mat, rdirs, cases in MATERIALS:
        if only and mat not in only:
            continue
        ref_files = []
        for rd in rdirs:
            ref_files += sorted(f for f in glob.glob(os.path.join(refs, rd, "*")) if f.lower().endswith((".jpg", ".jpeg", ".png")))
        rows = []
        for c in cases:
            st = stills_for(run, c)
            if st:
                rows.append((c, st))
        if not rows and not ref_files:
            continue
        ncol = max([len(ref_files[:6])] + [min(len(s), 8) for _, s in rows] + [1])
        H = 40 + (th + 34) * (1 + sum((len(s) + 7) // 8 for _, s in rows))
        W = 200 + ncol * (tw + 6)
        img = Image.new("RGB", (W, H), (22, 22, 24))
        d = ImageDraw.Draw(img)
        d.text((10, 8), "REVIEW %s  |  run %s  |  top row = real reference photos (licence / source in refs/*.json)" % (mat, os.path.basename(run)), fill=(235, 235, 235), font=fb)
        y = 40
        d.text((8, y + 4), "REFERENCE", fill=(250, 210, 120), font=fl)
        x = 200
        for f in ref_files[:6]:
            try:
                im = Image.open(f).convert("RGB")
                im.thumbnail((tw, th))
                img.paste(im, (x, y))
                meta = os.path.splitext(f)[0] + ".json"
                cap = os.path.basename(f)[:40]
                if os.path.exists(meta):
                    m = json.load(open(meta))
                    cap = ("%s | %s" % (m.get("lic", "?"), m.get("note") or m.get("title", "")))[:62]
                d.text((x + 2, y + th + 3), cap, fill=(200, 190, 150), font=fs_)
            except Exception as ex:  # noqa
                d.text((x + 4, y + 4), "bad %s" % ex, fill=(255, 80, 80), font=fs_)
            x += tw + 6
        y += th + 34
        for c, st in rows:
            for k in range(0, len(st), 8):
                if k == 0:
                    d.text((8, y + 4), c, fill=(160, 210, 255), font=fl)
                x = 200
                for f in st[k:k + 8]:
                    try:
                        im = Image.open(f).convert("RGB")
                        im.thumbnail((tw, th))
                        img.paste(im, (x, y))
                    except Exception as ex:  # noqa
                        d.text((x + 4, y + 4), "bad %s" % ex, fill=(255, 80, 80), font=fs_)
                    cap = os.path.basename(f)[3 + len(c) + 1:-4]
                    d.text((x + 2, y + th + 3), cap[:60], fill=(200, 200, 200), font=fs_)
                    x += tw + 6
                y += th + 34
        p = os.path.join(out, "REVIEW_%s.jpg" % mat)
        img.save(p, quality=87)
        paths.append(p)
        print(p)


if __name__ == "__main__":
    main()
