"""log.py <tag> <decision> "<change>" <png...> : append one VIEWMODEL row to ue_scripts/hillclimb/results.csv
(whole-frame score.py mean + metrics, and the viewmodel crop distance vs CoD particle-lighting-001 in the change text)."""
import sys, os, time, csv
sys.path.insert(0, os.path.dirname(__file__))
sys.path.insert(0, "/mnt/c/Users/confido_employee/ue_scripts/hillclimb")
import numpy as np
from metrics import load, metrics
from score import gap, W
import vmcmp
tag, dec, change, files = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
sc, ms, cds = [], [], []
for p in files:
    m = metrics(load(p)); ms.append(m)
    tot = sum(w * gap(m[k], k)[0] for k, w in W.items()) / sum(W.values()); sc.append(tot)
    cds.append(vmcmp.dist(vmcmp.cm(vmcmp.crop(vmcmp.load(p))), vmcmp.refm()))
avg = lambda k: float(np.mean([m[k] for m in ms]))
row = [time.strftime("%Y-%m-%d %H:%M"), "VIEWMODEL", tag, len(files), "%.4f" % np.mean(sc)]
row += ["%.4f" % avg(k) for k in ("edge_density", "local_contrast", "hf_ratio", "lap_var")]
row += ["%+.3f" % gap(avg(k), k)[1] for k in ("edge_density", "local_contrast", "hf_ratio", "lap_var")]
row += [dec, "%s | vm-crop dist %.3f" % (change, float(np.mean(cds)))]
with open("/mnt/c/Users/confido_employee/ue_scripts/hillclimb/results.csv", "a", newline="") as f:
    csv.writer(f).writerow(row)
print(",".join(str(x) for x in row))
