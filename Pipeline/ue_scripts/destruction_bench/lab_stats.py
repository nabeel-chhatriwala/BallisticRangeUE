#!/usr/bin/env python3
"""Lumen switch A/B stats (agent QA): per segment CSV (one capture per level switch, made by lumen_ab.sh) -> p90s in time windows
after the switch. Time = running sum of FrameTime from the capture start (= the switch frame).
usage: lab_stats.py <LAB_dir>            -> table on stdout + <LAB_dir>/lab.json
       lab_stats.py --compare <LAB_dir>... -> one table across runs (frame p90 / gpu p90 per window)"""
import csv
import json
import math
import os
import sys

WIN = [(0, 20), (20, 40), (40, 60), (60, 90)]
CUM = [20, 40, 60]


def pct(a, p):
    a = sorted(a)
    if not a:
        return None
    k = max(0, min(len(a) - 1, int(math.ceil(p / 100.0 * len(a))) - 1))
    return round(a[k], 1)


def load(path):
    rows = list(csv.reader(open(path, errors="replace")))
    if rows and rows[-1] and rows[-1][0] == "[HasHeaderRowAtEnd]":
        hdr, body = rows[-2], rows[1:-2]
    else:
        hdr, body = rows[0], rows[1:]
    data = [r for r in body if r and not r[0].startswith("[")]
    cols = {}
    for i, h in enumerate(hdr):
        v = []
        for r in data:
            try:
                v.append(float(r[i]))
            except (ValueError, IndexError):
                v.append(float("nan"))
        cols[h] = v
    return cols


def seg_stats(path):
    c = load(path)
    ft = c.get("FrameTime", [])
    t, acc = [], 0.0
    for x in ft:
        acc += x if x == x else 0.0
        t.append(acc / 1000.0)
    out = {"frames": len(ft), "dur": round(acc / 1000.0, 1)}

    def sel(name, lo, hi):
        v = c.get(name, [])
        return [v[i] for i in range(min(len(v), len(t))) if lo <= t[i] < hi and v[i] == v[i]]
    for key, name in (("frame", "FrameTime"), ("gpu", "GPUTime"), ("rt", "RenderThreadTime"), ("gt", "GameThreadTime")):
        out[key] = {"win": [pct(sel(name, lo, hi), 90) for lo, hi in WIN], "cum": [pct(sel(name, 0, hi), 90) for hi in CUM],
                    "all": pct(sel(name, 0, 1e9), 90)}
    out["stall_ms"] = round(max(sel("FrameTime", 0, 3) or [0]), 0)
    # GPU passes: mean in the first 20 s vs the last window -> biggest transient contributors
    gp = []
    for name in c:
        if not name.startswith("GPU/"):
            continue
        a, b = sel(name, 0, 20), sel(name, 60, 90)
        if a and b:
            gp.append((sum(a) / len(a) - sum(b) / len(b), name, sum(a) / len(a), sum(b) / len(b)))
    gp.sort(reverse=True)
    out["gpu_transient"] = [[n[4:], round(x, 2), round(y, 2)] for d, n, x, y in gp[:6]]
    return out


def fmt(v):
    return "  -  " if v is None else "%5.1f" % v


def one(d):
    res = {}
    for line in open(os.path.join(d, "segs.txt")):
        p = line.split(" ", 2)
        if len(p) < 3:
            continue
        name, lvl, path = p[0], p[1], p[2].strip()
        if not os.path.exists(path):
            print("%-10s missing %s" % (name, path))
            continue
        res[name] = seg_stats(path)
    json.dump(res, open(os.path.join(d, "lab.json"), "w"), indent=1)
    # the cvar readouts (lumen_ab.sh prints them after each level's capture) -> proves which values each level ran with
    gl = os.path.join(d, "game.log")
    if os.path.exists(gl):
        import re
        seq, cur = [], {}
        for line in open(gl, errors="replace"):
            m = re.search(r'\](sg\.GlobalIlluminationQuality|r\.LumenScene\.SurfaceCache\.AtlasSize|r\.Lumen\.TraceMeshSDFs\.Allow|'
                          r'r\.LumenScene\.SurfaceCache\.CardMinResolution) = "([^"]*)"\s+LastSetBy: (\w+)', line)
            if m:
                cur[m.group(1).split(".")[-1]] = m.group(2) + ("" if m.group(3) == "Scalability" or m.group(1).startswith("sg.") else "(" + m.group(3) + ")")
                if m.group(1).endswith("CardMinResolution"):
                    seq.append("GI%s: atlas %s meshSDF %s cardMin %s" % (cur.get("GlobalIlluminationQuality"), cur.get("AtlasSize"),
                                                                      cur.get("Allow"), cur.get("CardMinResolution")))
        print("cvar readouts in order: " + " | ".join(seq))
        # shader-compile pollution: compile-related log lines inside each capture (k-th "Capture Starting" .. k-th "Capture Ended")
        spans, cnt, inside = [], 0, False
        cre = re.compile(r"LogShaderCompilers|ShaderCompileWorker|shaders left|Compiling \d+ shaders|LogMaterial.*[Cc]ompil", re.I)
        for line in open(gl, errors="replace"):
            if "LogCsvProfiler: Display: Capture Starting" in line:
                inside, cnt = True, 0
            elif "LogCsvProfiler: Display: Capture Ended" in line:
                spans.append(cnt); inside = False
            elif inside and cre.search(line):
                cnt += 1
        names = list(res)
        print("shader-compile log lines per capture: " + ", ".join("%s %d" % (names[i] if i < len(names) else "#%d" % i, n) for i, n in enumerate(spans)))
    print("run %s  (p90 ms; windows = seconds after the switch frame; cum = p90 over the first N s)" % os.path.basename(d.rstrip("/")))
    print("segment     frames  dur | frame p90: 0-20 20-40 40-60 60-90 | cum 0-20 0-40 0-60 | gpu p90: 0-20 20-40 40-60 60-90 | rt 0-20 60-90 | gt 0-20 60-90 | stall")
    for name, s in res.items():
        f, g, r, gt = s["frame"], s["gpu"], s["rt"], s["gt"]
        print("%-10s %6d %5.0f |           %s %s %s %s |     %s %s %s |         %s %s %s %s |  %s %s |  %s %s | %4.0f" % (
            name, s["frames"], s["dur"], *map(fmt, f["win"]), *map(fmt, f["cum"]), *map(fmt, g["win"]),
            fmt(r["win"][0]), fmt(r["win"][3]), fmt(gt["win"][0]), fmt(gt["win"][3]), s["stall_ms"]))
    print()
    print("GPU passes with the biggest 0-20 s excess over 60-90 s (mean ms: first 20 s / 60-90 s):")
    for name, s in res.items():
        if s["gpu_transient"] and name[-2:] in ("L2", "L3", "L4"):
            print("  %-8s %s" % (name, " | ".join("%s %.2f/%.2f" % tuple(x) for x in s["gpu_transient"][:5])))


def compare(dirs):
    runs = [(os.path.basename(d.rstrip("/")), json.load(open(os.path.join(d, "lab.json")))) for d in dirs]
    names = []
    for _, r in runs:
        names += [n for n in r if n not in names]
    print("frame p90 ms (windows after the switch; cum0-20/0-40/0-60) | gpu p90 ms (0-20 / 60-90)")
    for n in names:
        for rn, r in runs:
            s = r.get(n)
            if not s:
                continue
            f, g = s["frame"], s["gpu"]
            print("%-9s %-12s frame %s %s %s %s | cum %s %s %s | gpu %s %s | stall %4.0f" % (
                n, rn, *map(fmt, f["win"]), *map(fmt, f["cum"]), fmt(g["win"][0]), fmt(g["win"][3]), s["stall_ms"]))
        print()


if __name__ == "__main__":
    if sys.argv[1] == "--compare":
        compare(sys.argv[2:])
    else:
        one(sys.argv[1])
