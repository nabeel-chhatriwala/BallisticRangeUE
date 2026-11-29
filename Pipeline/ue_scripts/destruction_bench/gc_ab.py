#!/usr/bin/env python3
"""GC frame cost per bench run (agent QA): needs -LogCmds="LogGarbage Log".

usage: gc_ab.py <bench out dir> [<bench out dir> ...]
For every "Collecting garbage" log line it maps the log's frame counter ([n] = GFrameCounter % 1000) onto the absolute frame of
bench_frames.csv and reports the frame cost (max wall / gt over the GC frame .. +2, harness time removed) next to the engine's
own phase timings (reachability total / iterations, gather, unhash, purge). Also counts ensures / errors / crashes and the GCs
whose log says "Incrementally". Prints one summary line per run: GC frames, their median / max frame ms, phase medians."""
import csv
import os
import re
import statistics
import sys

LINE = re.compile(r"^\[(\d{4}\.\d\d\.\d\d-\d\d\.\d\d\.\d\d:\d{3})\]\[\s*(\d+)\](\w+): (?:(\w+): )?(.*)$")


def med(a):
    return round(statistics.median(a), 2) if a else None


def run(d):
    frames = {}
    with open(os.path.join(d, "bench_frames.csv"), newline="") as f:
        for r in csv.DictReader(f):
            try:
                frames[int(r["frame"])] = (float(r["wall_ms"]), float(r["gt_ms"]), float(r["harness_ms"]), float(r["t"]))
            except (KeyError, ValueError):
                pass
    if not frames:
        return None
    first = min(frames)
    absf = None
    gcs = []
    cur = None
    bad = {"ensure": 0, "error": 0, "fatal": 0}
    bad_lines = []
    with open(os.path.join(d, "run.log"), errors="replace") as f:
        for line in f:
            m = LINE.match(line.rstrip("\n"))
            if not m:
                continue
            c = int(m.group(2))
            cat, verb, msg = m.group(3), m.group(4) or "", m.group(5)
            if absf is None:
                if "BRBENCH begin" in msg:
                    absf = first - (first % 1000) + c
                    if absf > first + 500:
                        absf -= 1000
                continue
            base = absf - (absf % 1000) + c
            if base < absf:
                base += 1000
            absf = base
            if "Ensure condition failed" in msg or "ensure" in msg.lower() and cat == "LogOutputDevice":
                bad["ensure"] += 1
                bad_lines.append(msg[:160])
            if verb == "Error":
                bad["error"] += 1
                if len(bad_lines) < 12:
                    bad_lines.append(("%s: %s" % (cat, msg))[:160])
            if verb == "Fatal" or "Assertion failed" in msg or "Unhandled Exception" in msg:
                bad["fatal"] += 1
                bad_lines.append(msg[:160])
            if cat != "LogGarbage":
                continue
            if "ollecting garbage" in msg:
                cur = {"frame": absf, "incremental": "Incrementally" in msg, "resuming": msg.startswith("Resuming"), "iters": [], "reach": None,
                       "gather": None, "unhash": None, "purge": None}
                gcs.append(cur)
            elif cur is not None:
                mm = re.search(r"GC Reachability iteration time: ([\d.]+) ms", msg)
                if mm:
                    cur["iters"].append(float(mm.group(1)))
                mm = re.search(r"GC Reachability Analysis total time: ([\d.]+) ms", msg)
                if mm:
                    cur["reach"] = float(mm.group(1))
                mm = re.search(r"([\d.]+) ms for Gather Unreachable Objects", msg)
                if mm:
                    cur["gather"] = float(mm.group(1))
                mm = re.search(r"([\d.]+) ms for .*unhashing unreachable objects", msg)
                if mm:
                    cur["unhash"] = (cur["unhash"] or 0.0) + float(mm.group(1))
                mm = re.search(r"GC purged .* in ([\d.]+)ms", msg)
                if mm:
                    cur["purge"] = float(mm.group(1))
    rows = []
    for g in gcs:
        fr = [frames[k] for k in range(g["frame"] - 1, g["frame"] + 3) if k in frames]
        if not fr:
            continue
        wall = max(max(1.0, w - h) for w, _, h, _ in fr)
        gt = max(x for _, x, _, _ in fr)
        rows.append(dict(g, wall=wall, gt=gt, t=fr[0][3]))
    return {"dir": os.path.basename(d.rstrip("/")), "gcs": rows, "bad": bad, "bad_lines": bad_lines}


def main():
    for d in sys.argv[1:]:
        r = run(d)
        if not r:
            print(d, "no frames")
            continue
        g = r["gcs"]
        print("== %s: %d GCs (%d incremental), ensures %d, errors %d, fatal %d" % (
            r["dir"], len(g), sum(1 for x in g if x["incremental"]), r["bad"]["ensure"], r["bad"]["error"], r["bad"]["fatal"]))
        for x in g:
            print("   t %6.1f s frame %7d %-5s frame ms %6.1f (gt %6.1f) | reach %s (iters %d, max %s) gather %s unhash %s purge %s" % (
                x["t"], x["frame"], ("resume" if x["resuming"] else "incr") if x["incremental"] else "full", x["wall"], x["gt"], x["reach"], len(x["iters"]),
                max(x["iters"]) if x["iters"] else None, x["gather"], x["unhash"], x["purge"]))
        per = [x for x in g if x["t"] > 15.0]   # after the level settled (each incremental iteration counts as its own frame)
        print("   periodic GCs: frame ms median %s max %s | reach median %s | gather median %s" % (
            med([x["wall"] for x in per]), max([x["wall"] for x in per], default=None), med([x["reach"] for x in per if x["reach"]]),
            med([x["gather"] for x in per if x["gather"]])))
        for b in r["bad_lines"][:8]:
            print("   !", b)


if __name__ == "__main__":
    main()
