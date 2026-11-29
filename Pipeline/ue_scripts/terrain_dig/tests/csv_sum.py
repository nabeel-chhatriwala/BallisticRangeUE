# TERRAIN: medians of CSV profiler captures (one file per csvprofile start/stop window).
#   python3 csv_sum.py <label=csvfile> ...   -> FrameTime / GameThread / RenderThread / GPU + the largest GPU/ passes
import csv, sys, statistics
csv.field_size_limit(1 << 30)
res = {}
for arg in sys.argv[1:]:
    lab, f = arg.split("=", 1)
    rows = list(csv.reader(open(f, errors="ignore")))
    hdr = rows[0]
    data = [r for r in rows[1:] if len(r) == len(hdr)]
    data = data[len(data) // 10:]          # skip the first 10 % (settle)
    m = {}
    for i, h in enumerate(hdr):
        if h in ("FrameTime", "GameThreadTime", "RenderThreadTime", "GPUTime") or h.startswith("GPU/"):
            v = []
            for r in data:
                try:
                    v.append(float(r[i]))
                except ValueError:
                    pass
            if v:
                m[h] = statistics.median(v)
    m["_frames"] = len(data)
    res[lab] = m
labs = list(res)
print("%-28s" % "" + "".join("%14s" % l for l in labs))
for k in ("_frames", "FrameTime", "GameThreadTime", "RenderThreadTime", "GPUTime"):
    print("%-28s" % k + "".join("%14.2f" % res[l].get(k, float("nan")) for l in labs))
keys = sorted({k for l in labs for k in res[l] if k.startswith("GPU/")}, key=lambda k: -max(res[l].get(k, 0) for l in labs))
for k in keys[:22]:
    print("%-28s" % k[:28] + "".join("%14.3f" % res[l].get(k, 0.0) for l in labs))
