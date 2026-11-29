"""CLUTTER hill-climb scorer: hc.py <tag> [desc] [decision]  -> scores ue_shots/hc_clutter/<shot><tag>.png against the CoD ranges,
prints per-shot SCORE + focus metrics (edge_density, local_contrast, hf_ratio, lap_var) with signed gaps; if <shot><tag>_off.png exist
(cap.py ab:true = same lighting, Clutter_*/CltDecal_* hidden) also the control score and the delta on-off.
With desc given, appends a row to ue_scripts/hillclimb/results.csv.  run: ~/ai-video/venv/bin/python -I hc.py _i01 "desc" keep"""
import sys, os, json, time, csv
sys.path.insert(0, "/mnt/c/Users/confido_employee/ue_scripts/hillclimb")
from metrics import load, metrics
import score as S
SH = "/mnt/c/Users/confido_employee/ue_shots/hc_clutter"
CSV = "/mnt/c/Users/confido_employee/ue_scripts/hillclimb/results.csv"
FOC = ["edge_density", "local_contrast", "hf_ratio", "lap_var"]
SHOTS = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "cap_bench.json")))["shots"]


def score(p):
    m = metrics(load(p)); tot = wt = 0; g = {}
    for k, w in S.W.items():
        d, s = S.gap(m[k], k); tot += w * d; wt += w; g[k] = s
    return tot / wt, m, g


def run(tag, quiet=False):
    rows = []
    for sh in SHOTS:
        p = "%s/%s%s.png" % (SH, sh, tag)
        if os.path.exists(p):
            rows.append((sh,) + score(p))
    n = max(1, len(rows))
    ms = sum(r[1] for r in rows) / n
    mm = {k: sum(r[2][k] for r in rows) / n for k in FOC}
    mg = {k: sum(r[3][k] for r in rows) / n for k in FOC}
    if not quiet:
        print("%-13s %6s | %s" % ("shot" + tag, "SCORE", " ".join("%16s" % k for k in FOC)))
        for sh, sc, m, g in rows:
            print("%-13s %6.3f | %s" % (sh, sc, " ".join("%8.4f(%+5.2f)" % (m[k], g[k]) for k in FOC)))
        print("%-13s %6.3f | %s" % ("MEAN", ms, " ".join("%8.4f(%+5.2f)" % (mm[k], mg[k]) for k in FOC)))
    return rows, ms, mm, mg


tag = sys.argv[1]
rows, ms, mm, mg = run(tag)
off = None
if os.path.exists("%s/%s%s_off.png" % (SH, SHOTS[0], tag)):
    orows, oms, omm, omg = run(tag + "_off", quiet=True)
    print("%-13s %6.3f | %s" % ("CONTROL(off)", oms, " ".join("%8.4f(%+5.2f)" % (omm[k], omg[k]) for k in FOC)))
    print("%-13s %+6.3f | %s" % ("DELTA on-off", ms - oms, " ".join("%+8.4f       " % (mm[k] - omm[k]) for k in FOC)))
    print("per-shot dSCORE:", " ".join("%s %+.3f" % (a[0], a[1] - b[1]) for a, b in zip(rows, orows)))
    off = oms
if len(sys.argv) > 2:
    new = not os.path.exists(CSV)
    with open(CSV, "a", newline="") as f:
        w = csv.writer(f)
        if new:
            w.writerow(["time", "agent", "tag", "n_shots", "score_mean"] + FOC + ["gap_" + k for k in FOC] + ["decision", "change"])
        w.writerow([time.strftime("%Y-%m-%d %H:%M"), "CLUTTER", tag, len(rows), "%.4f" % ms] + ["%.4f" % mm[k] for k in FOC] +
                   ["%+.3f" % mg[k] for k in FOC] + [sys.argv[3] if len(sys.argv) > 3 else "",
                    sys.argv[2] + ("" if off is None else " [control(off) score %.4f]" % off)])
    print("logged ->", CSV)
