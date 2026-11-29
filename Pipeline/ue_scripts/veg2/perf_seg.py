# median GPU stats per frame segment: perf_seg.py <csv> a:b c:d ...
import csv, sys, statistics as st
csv.field_size_limit(10**9)
rows = [r for r in csv.reader(open(sys.argv[1], newline=''))]
h = rows[0]
data = [r for r in rows[1:] if len(r) >= len(h)]
keys = ["GPUTime", "GPU/ShadowDepths", "GPU/Basepass", "GPU/Prepass", "GPU/NaniteVisBuffer", "GPU/RenderVelocities", "GPU/LumenSceneUpdate", "GPU/LumenScreenProbeGather"]
for seg in sys.argv[2:]:
    a, b = map(int, seg.split(":"))
    out = []
    for k in keys:
        if k in h:
            i = h.index(k)
            v = []
            for r in data[a:b]:
                try: v.append(float(r[i]))
                except ValueError: pass
            out.append("%s=%.2f" % (k.replace("GPU/", ""), st.median(v) if v else -1))
    print(seg, " ".join(out))
