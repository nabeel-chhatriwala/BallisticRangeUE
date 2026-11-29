import csv, sys, statistics as st
csv.field_size_limit(10**9)
rows = list(csv.reader(open(sys.argv[1], newline='')))
hdr = rows[0]
skip = int(sys.argv[2]) if len(sys.argv) > 2 else 600
fi = hdr.index("FrameTime")
data = []
for r in rows[1:]:
    if len(r) < len(hdr):
        continue
    try:
        float(r[fi])
    except ValueError:
        continue
    data.append(r)
data = data[skip:]
print("frames", len(data))
res = []
seen = set()
for i, k in enumerate(hdr):
    if k in seen or not (k in ("FrameTime", "GameThreadTime", "RenderThreadTime", "GPUTime", "RHIThreadTime") or k.startswith("GPU/")):
        continue
    seen.add(k)
    v = []
    for r in data:
        try:
            v.append(float(r[i]))
        except ValueError:
            pass
    if v:
        res.append((st.median(v), k))
for m, k in sorted(res, reverse=True)[:28]:
    print("%-40s median %6.2f ms" % (k, m))
