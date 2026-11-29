"""Contact sheets for a -BRDestTest run (agent FXTEST).

usage: ~/ai-video/venv/bin/python -I contact_sheet.py <run dir> [--rows 6] [--thumb 400] [--only d03,d04]
Reads <run dir>/summary.json + the stills; one row per target (label column: material, object, per-shot results / timings),
stills left to right in time order. Writes <run dir>/SHEET_<n>.jpg (and prints the paths).
"""
import json
import os
import sys

from PIL import Image, ImageDraw, ImageFont


def font(sz):
    for f in ("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "C:/Windows/Fonts/arial.ttf", "/mnt/c/Windows/Fonts/arial.ttf"):
        if os.path.exists(f):
            return ImageFont.truetype(f, sz)
    return ImageFont.load_default()


def main():
    args = sys.argv[1:]
    run = args[0]
    rows_per = 6
    thumb_w = 400
    only = None
    i = 1
    while i < len(args):
        if args[i] == "--rows":
            rows_per = int(args[i + 1]); i += 2
        elif args[i] == "--thumb":
            thumb_w = int(args[i + 1]); i += 2
        elif args[i] == "--only":
            only = args[i + 1].split(","); i += 2
        else:
            i += 1
    s = json.load(open(os.path.join(run, "summary.json")))
    targets = s.get("targets", [])
    stills = s.get("stills", [])
    shots = s.get("shots", [])
    rows = {}
    for st in stills:
        f = st["file"]
        if only and not any(f.startswith(o) for o in only):
            continue
        if not os.path.exists(os.path.join(run, f)):
            continue
        rows.setdefault(st["target"], []).append(f)
    keys = sorted(rows, key=lambda k: min(stills.index(x) for x in stills if x["file"] in rows[k]))
    th = thumb_w * 9 // 16
    label_w = 330
    max_cols = max((len(v) for v in rows.values()), default=1)
    max_cols = min(max_cols, 12)
    f_small, f_lab, f_big = font(13), font(14), font(17)
    out = []
    for p in range(0, len(keys), rows_per):
        page = keys[p:p + rows_per]
        # rows longer than max_cols wrap
        lines = []
        for k in page:
            fs = rows[k]
            for c in range(0, len(fs), max_cols):
                lines.append((k, fs[c:c + max_cols], c == 0))
        W = label_w + max_cols * (thumb_w + 4) + 4
        H = len(lines) * (th + 24) + 30
        img = Image.new("RGB", (W, H), (24, 24, 26))
        d = ImageDraw.Draw(img)
        d.text((8, 6), "%s  suite=%s  classify_stub=%s  wall %.0f s" % (os.path.basename(run.rstrip("/")), s.get("suite"), s.get("classify_stub"),
                                                                       s.get("wall_s", 0)), fill=(230, 230, 230), font=f_big)
        y = 30
        for k, fs, first in lines:
            if first:
                t = targets[k] if 0 <= k < len(targets) else {"name": "?", "mat": "?", "bench_m": 0}
                txt = ["#%d %s" % (k, t.get("mat")), t.get("name", "")[:44], t.get("name", "")[44:88], "bench %.0f m  r %s cm" % (t.get("bench_m", 0), t.get("radius_cm"))]
                for sh in shots:
                    if sh["target"] == k:
                        res = sh["result"].replace("MISS - ", "").replace("impact at", "@")[:22]
                        txt.append("%s %-5s E%5.0f miss%5.0f h%4.0fms d%d>%d b%d>%d" % (sh["label"][:7], sh["gun"], sh["energy_j"], sh["miss_cm"], sh["hitch_ms"],
                                                                                   sh["damaged"][0], sh["damaged"][1], sh["debris"][0], sh["debris"][1]))
                        if res:
                            txt.append("   " + res)
                for j, tl in enumerate(txt[:int(th / 12) + 1]):
                    d.text((6, y + j * 12), tl, fill=(220, 220, 200) if j < 4 else (170, 190, 210), font=f_small if j else f_lab)
            x = label_w
            for f in fs:
                try:
                    im = Image.open(os.path.join(run, f)).convert("RGB")
                    im.thumbnail((thumb_w, th))
                    img.paste(im, (x, y))
                except Exception as ex:  # noqa
                    d.text((x + 4, y + 4), "bad %s" % ex, fill=(255, 80, 80), font=f_small)
                cap = os.path.splitext(f)[0].split("_", 2)[-1]
                d.text((x + 2, y + th + 3), cap[:52], fill=(200, 200, 200), font=f_small)
                x += thumb_w + 4
            y += th + 24
        path = os.path.join(run, "SHEET_%d.jpg" % (p // rows_per + 1))
        img.save(path, quality=88)
        out.append(path)
    for o in out:
        print(o)


if __name__ == "__main__":
    main()
