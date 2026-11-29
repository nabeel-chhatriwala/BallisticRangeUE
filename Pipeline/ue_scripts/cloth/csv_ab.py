# W9 MHCLOTH: medians / p90 of FrameTime, GameThread, RenderThread, GPU per CSV capture (tolerant of rows with extra columns).
import csv, sys, statistics
csv.field_size_limit(1 << 30)
print("%-8s %6s %22s %22s %22s %22s %22s" % ("capture", "frames", "Frame med/p90", "Game med/p90", "Render med/p90", "GPU med/p90", "GPU mem MB med/p90"))
for arg in sys.argv[1:]:
    lab, f = arg.split("=", 1)
    rows = list(csv.reader(open(f, errors="ignore")))
    hdr = rows[0]
    idx = {h: hdr.index(h) for h in ("FrameTime", "GameThreadTime", "RenderThreadTime", "GPUTime", "GPUMem/LocalUsedMB") if h in hdr}
    data = [r for r in rows[1:] if len(r) > max(idx.values()) and r[idx["FrameTime"]][:1].isdigit()]
    data = data[len(data) // 10:]
    out = []
    for h in ("FrameTime", "GameThreadTime", "RenderThreadTime", "GPUTime", "GPUMem/LocalUsedMB"):
        v = sorted(float(r[idx[h]]) for r in data if r[idx[h]].replace(".", "", 1).isdigit())
        out.append("%9.2f / %6.2f" % (statistics.median(v), v[int(0.9 * (len(v) - 1))]) if v else "n/a")
    print("%-8s %6d %22s %22s %22s %22s %22s" % (lab, len(data), *out))
