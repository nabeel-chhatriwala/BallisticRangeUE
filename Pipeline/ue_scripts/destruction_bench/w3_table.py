#!/usr/bin/env python3
"""Wave-3 numbers table (agent QA): one column per bench run (bench_summary.json), rows = the headline metrics.

usage: w3_table.py tagA[=Label] tagB[=Label] ...   (runs under C:/Users/confido_employee/ue_shots/destruction/bench/<tag>)
Missing metrics print '-'. Markdown table on stdout.
"""
import json
import os
import sys

ROOT = "/mnt/c/Users/confido_employee/ue_shots/destruction/bench"


def get(d, *path):
    for p in path:
        if d is None:
            return None
        if isinstance(p, int):
            d = d[p] if isinstance(d, list) and len(d) > p else None
        else:
            d = d.get(p) if isinstance(d, dict) else None
    return d


def fmt(v):
    if v is None:
        return "-"
    if isinstance(v, float):
        return "%.1f" % v
    return str(v)


def first(lst, name=None):
    for r in lst or []:
        if (name is None or r.get("name") == name) and not r.get("skipped"):
            return r
    return None


def rec(s):
    return [x for x in get(s, "w3", "recursion") or [] if not x.get("skipped")]


def sus(s):
    return first(get(s, "w3", "sustained"))


def pair(r, *keys):
    if not r:
        return None
    return " / ".join(fmt(get(r, *k) if isinstance(k, tuple) else r.get(k)) for k in keys)


def rec_pass(s):
    r = rec(s)
    return "%d/%d" % (sum(1 for x in r if x.get("pass")), len(r)) if r else None


def rec_depth(s):
    if not rec(s):
        return None
    return "/".join(fmt(get(first(get(s, "w3", "recursion"), n), "depth")) for n in ("rec_melon", "rec_cinder", "rec_pine", "rec_glass", "rec_drum"))


def rec_gt(s):
    r = rec(s)
    if not r:
        return None
    return "%s / %s" % (fmt(max((get(x, "gt_peak", "p50") or 0) for x in r)), fmt(max((get(x, "gt_peak", "max") or 0) for x in r)))


def terrain(s):
    t = get(s, "w3", "terrain")
    if not t:
        return None
    return "%s / %s" % (fmt(get(first(t, "ter_ground"), "crater_depth_cm")), fmt(get(first(t, "ter_berm"), "crater_depth_cm")))


def soak(s):
    r = first(get(s, "w3", "soak"))
    return "%s / %s" % (r.get("restored"), fmt(r.get("fps_low1"))) if r else None


def blast(s):
    b = s.get("blasts") or []
    return max((x.get("worst_frame") or 0 for x in b), default=None) if b else None


ROWS = [
    ("w2 cases: GT/hit p50 (ms)", lambda s: get(s, "hit_gt_peak", "p50")),
    ("w2 cases: GT/hit p99 (ms)", lambda s: get(s, "hit_gt_peak", "p99")),
    ("w2 cases: GT/hit max (ms)", lambda s: get(s, "hit_gt_peak", "max")),
    ("w2 cases: GT frames > 25 ms", lambda s: get(s, "frames", "over25_gt")),
    ("w2 cases: worst GT frame (ms)", lambda s: get(s, "frames", "worst_gt")),
    ("w2 cases: median frame wall (ms)", lambda s: get(s, "frames", "median_wall")),
    ("1 kg blast worst GT frame (ms)", blast),
    ("recursion pass (cases)", rec_pass),
    ("recursion depth melon/cinder/pine/glass/drum", rec_depth),
    ("recursion GT/hit p50 / max (ms)", rec_gt),
    ("sustained FPS avg", lambda s: get(sus(s), "fps_avg")),
    ("sustained FPS 1 % low", lambda s: get(sus(s), "fps_low1")),
    ("sustained GT p50 / p99 (ms)", lambda s: pair(sus(s), ("gt", "p50"), ("gt", "p99"))),
    ("sustained RT p50 / p99 (ms)", lambda s: pair(sus(s), ("rt", "p50"), ("rt", "p99"))),
    ("sustained GPU p50 / p99 (ms)", lambda s: pair(sus(s), ("gpu", "p50"), ("gpu", "p99"))),
    ("sustained worst frame / >50 ms (no blast)", lambda s: pair(sus(s), "worst_frame", "over50")),
    ("  of the >50 ms: within 5 s after a blast", lambda s: get(sus(s), "over50_postblast5s")),
    ("sustained governor level min / budget min %", lambda s: pair(sus(s), "level_min", "budget_min")),
    ("sustained pieces max / awake max", lambda s: pair(sus(s), "pieces_max", "awake_max")),
    ("sustained memory start / end (MB)", lambda s: pair(sus(s), "mem_start", "mem_end")),
    ("sustained GT / RT / GPU p90 (ms)", lambda s: pair(sus(s), ("gt", "p90"), ("rt", "p90"), ("gpu", "p90"))),
    ("physics wait (EventWait/EndPhysics) p90 / p99 (ms)", lambda s: pair(s.get("csv"), ("physics_wait", "p90"), ("physics_wait", "p99"))),
    ("terrain crater ground / berm (cm)", terrain),
    ("soak working set start / before H / after H (MB)", lambda s: pair(first(get(s, "w3", "soak")), "mem_before_soak", "mem_before_H", "mem_after_H")),
    ("soak restored / 1 % low", soak),
    ("ensures / log errors", lambda s: "%s / %s" % (s.get("ensures"), len(s.get("log_errors") or []))),
]


def main():
    cols = []
    for a in sys.argv[1:]:
        tags, _, label = a.partition("=")
        # "w2run+susrun+recrun": the wave-2 headline from the first run that has shots, wave-3 sections merged from all
        s = {}
        for tag in tags.split("+"):
            p = os.path.join(ROOT, tag, "bench_summary.json")
            if not os.path.exists(p):
                continue
            t = json.load(open(p))
            cp = os.path.join(ROOT, tag, "csv_stats.json")
            if os.path.exists(cp) and "csv" not in s:
                s["csv"] = json.load(open(cp))
            if not s.get("shots") and t.get("shots"):
                for k in ("hit_gt_peak", "frames", "blasts", "shots", "cases", "ensures", "log_errors"):
                    s[k] = t.get(k)
            if t.get("w3"):
                w = s.setdefault("w3", {})
                for k, v in t["w3"].items():
                    if isinstance(v, list):
                        w.setdefault(k, []).extend(v)
            s["ensures"] = (s.get("ensures") or 0) + (t.get("ensures") or 0) if "ensures" in s else t.get("ensures")
        cols.append((label or tags, s))
    print("| metric | " + " | ".join(c[0] for c in cols) + " |")
    print("|---|" + "---|" * len(cols))
    for name, fn in ROWS:
        vals = []
        for _, s in cols:
            try:
                vals.append(fmt(fn(s)) if s else "-")
            except Exception:
                vals.append("-")
        if any(v != "-" for v in vals):
            print("| %s | %s |" % (name, " | ".join(vals)))


if __name__ == "__main__":
    main()
