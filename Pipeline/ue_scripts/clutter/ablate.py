"""ablate.py <tag> : per-layer contribution from an ablation capture (cap.py variants '_x<name>' = that group hidden).
For each variant: mean SCORE over the shots that exist, delta vs ON (negative = hiding it IMPROVES the score -> layer hurts)."""
import sys, os, json, glob
sys.path.insert(0, "/mnt/c/Users/confido_employee/ue_scripts/hillclimb")
from metrics import load, metrics
import score as S
SH = "/mnt/c/Users/confido_employee/ue_shots/hc_clutter"
tag = sys.argv[1]
shots = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "cap_bench.json")))["shots"]
def sc(p):
    m = metrics(load(p)); t = w = 0
    for k, wt in S.W.items():
        d, s = S.gap(m[k], k); t += wt * d; w += wt
    return t / w
vars_ = sorted(set(os.path.basename(p)[len(s_) + len(tag):-4] for s_ in shots for p in glob.glob("%s/%s%s_*.png" % (SH, s_, tag))))
on = {s_: sc("%s/%s%s.png" % (SH, s_, tag)) for s_ in shots if os.path.exists("%s/%s%s.png" % (SH, s_, tag))}
print("ON mean %.4f over %d shots" % (sum(on.values()) / len(on), len(on)))
for v in vars_:
    d = {s_: sc("%s/%s%s%s.png" % (SH, s_, tag, v)) - on[s_] for s_ in on if os.path.exists("%s/%s%s%s.png" % (SH, s_, tag, v))}
    print("%-14s mean d %+.4f | %s" % (v, sum(d.values()) / max(1, len(d)), " ".join("%s %+.3f" % (k, x) for k, x in d.items() if abs(x) > 0.003)))
