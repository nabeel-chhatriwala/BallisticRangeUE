"""score.py <ours...> : distance of our shots to the CoD reference metric ranges (0 = inside every reference range).
Reference stats: ue_refs/cod/ref_stats.json (made by metrics.py over the exterior/daylight CoD frames; see README in that dir).
Per metric: d = max(0, lo-v, v-hi)/spread, spread = max(hi-lo, 0.15*|mid|+1e-3). Total = mean over weighted metrics. Lower is better.
Also prints the per-metric signed gap so you know which way to move (positive = ours too HIGH)."""
import sys, json, os
sys.path.insert(0, os.path.dirname(__file__))
from metrics import load, metrics
REF = json.load(open(r"/mnt/c/Users/confido_employee/ue_refs/cod/ref_stats.json"))
W = {"luma_mean":1,"luma_p5":1,"luma_p50":1,"luma_p95":1,"contrast":1.5,"chroma_mean":1.5,"sat_hsv_mean":1,"warmth":1,
     "shadow_tint_b_minus_r":1,"hi_tint_b_minus_r":1,"lap_var":1.5,"edge_density":2,"local_contrast":2,"hf_ratio":1.5,"dark_frac":0.5,"bright_frac":0.5}
def gap(v, k):
    xs = [r[k] for r in REF["frames"].values()]; lo, hi = min(xs), max(xs); mid = (lo+hi)/2
    sp = max(hi-lo, 0.15*abs(mid)+1e-3); d = max(0, lo-v, v-hi)/sp
    s = (v-hi)/sp if v > hi else (v-lo)/sp if v < lo else 0.0
    return d, s
if __name__ == "__main__":
    for p in sys.argv[1:]:
        m = metrics(load(p)); tot = 0; wt = 0; row = []
        for k, w in W.items():
            d, s = gap(m[k], k); tot += w*d; wt += w
            if abs(s) > 0.01: row.append("%s %+.2f" % (k, s))
        print("%-40s SCORE %.3f | %s" % (os.path.basename(p)[:40], tot/wt, "  ".join(row)))
