#!/usr/bin/env python3
"""Compare two destruction benchmark runs (agent QA).

usage: bench_compare.py <tagA|dirA> <tagB|dirB> [--cases]
Prints the headline metrics side by side, per-case GT peak p99 / worst frame / geo latency, and shots whose ballistic
outcome changed (same replayed command list -> same shots in the same order).
"""
import json
import os
import sys

ROOT = "/mnt/c/Users/confido_employee/ue_shots/destruction/bench"


def load(t):
    d = t if os.path.isdir(t) else os.path.join(ROOT, t)
    return json.load(open(os.path.join(d, "bench_summary.json")))


def g(d, *path):
    for p in path:
        if d is None:
            return None
        d = d.get(p) if isinstance(d, dict) else None
    return d


def fmt(v):
    return "-" if v is None else (("%.2f" % v) if isinstance(v, float) else str(v))


def main():
    a, b = load(sys.argv[1]), load(sys.argv[2])
    rows = [("shots", ("shots",)), ("GT/hit peak p50", ("hit_gt_peak", "p50")), ("GT/hit peak p90", ("hit_gt_peak", "p90")),
            ("GT/hit peak p99", ("hit_gt_peak", "p99")), ("GT/hit peak max", ("hit_gt_peak", "max")), ("GT/hit work p99", ("hit_gt_work", "p99")),
            ("frame hitch p99", ("hit_frame_hitch", "p99")), ("worst frame ms", ("frames", "worst")), ("worst GT ms", ("frames", "worst_gt")),
            ("frames >25 ms", ("frames", "over25")), ("GT frames >25 ms", ("frames", "over25_gt")), ("GT frames >16.7", ("frames", "over16_gt")),
            ("geo lat p50", ("geo_latency", "p50")), ("geo lat p90", ("geo_latency", "p90")), ("geo lat max", ("geo_latency", "max")),
            ("geo none", ("geo_latency", "none")), ("holes clean", ("holes", "hole")), ("holes rim", ("holes", "rim")), ("holes full", ("holes", "full")),
            ("holes stopped", ("holes", "stopped")), ("holes n", ("holes", "n"))]
    print("%-20s %14s %14s" % ("", a["tag"][:14], b["tag"][:14]))
    for name, path in rows:
        print("%-20s %14s %14s" % (name, fmt(g(a, *path)), fmt(g(b, *path))))
    for bl_a, bl_b in zip(a.get("blasts", []), b.get("blasts", [])):
        print("%-20s %14s %14s" % (bl_a["case"][:20] + " worst", fmt(bl_a["worst_frame"]), fmt(bl_b["worst_frame"])))
        print("%-20s %14s %14s" % ("  >25 ms frames", fmt(bl_a["over25"]), fmt(bl_b["over25"])))
    ma, mb = a.get("meshops") or {}, b.get("meshops") or {}
    print("%-20s %14s %14s" % ("meshops pen pass", fmt(ma.get("pen_pass")), fmt(mb.get("pen_pass"))))
    print("%-20s %14s %14s" % ("AR500 violations", len(a.get("ar500_violations", [])), len(b.get("ar500_violations", []))))
    if "--cases" in sys.argv or True:
        ca = {c["name"]: c for c in a["case_table"] if not c.get("skipped")}
        cb = {c["name"]: c for c in b["case_table"] if not c.get("skipped")}
        print("\n%-22s %17s %17s %15s" % ("case: GT peak p99", "A / B", "worst frame A / B", "geo max A / B"))
        for n in ca:
            if n in cb:
                print("%-22s %8s %8s %8s %8s %7s %7s" % (n[:22], fmt(g(ca[n], "gt_peak", "p99")), fmt(g(cb[n], "gt_peak", "p99")), fmt(ca[n]["worst_frame"]), fmt(cb[n]["worst_frame"]),
                                                       fmt(g(ca[n], "geo_lat", "max")), fmt(g(cb[n], "geo_lat", "max"))))
    sa, sb = a["shot_table"], b["shot_table"]
    ch = []
    for x, y in zip(sa, sb):
        if x["case"] == y["case"] and x["label"] == y["label"] and x["outcome"] != y["outcome"]:
            ch.append("%s %s: %s -> %s" % (x["case"], x["label"], x["outcome"], y["outcome"]))
    print("\noutcome changes: %d" % len(ch))
    for c in ch[:40]:
        print("  " + c)


if __name__ == "__main__":
    main()
