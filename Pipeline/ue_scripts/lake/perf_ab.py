# LAKE: GPU / CPU cost of the lake from a CSV capture of `lk.sh game ... -BRWaterTest -BRWaterScenes=perf_on,perf_off
# -csvGpuStats -csvCaptureFrames=N`: medians over the two windows logged as "BRWATER perf window ... starts at frame F".
#   ~/ai-video/venv/bin/python -I perf_ab.py <game log>
import csv, glob, os, re, sys
import numpy as np
csv.field_size_limit(1 << 30)
log = open(sys.argv[1], errors='ignore').read()
wins = [(m.group(1), int(m.group(2))) for m in re.finditer(r'BRWATER perf window (lake visible|lake HIDDEN) starts at frame (\d+)', log)]
start = re.search(r'LogCsvProfiler: Display: Capture started at frame (\d+)|Capture Starting:? Frame (\d+)', log)
f0 = int(next(g for g in start.groups() if g)) if start else 0
D = '/mnt/c/Users/confido_employee/AppData/Local/UnrealEngine/5.8/Saved/Profiling/CSV'
f = sorted(glob.glob(D + '/*.csv'), key=os.path.getmtime)[-1]
rows = list(csv.reader(open(f, errors='ignore')))
hdr = rows[0]
fti = hdr.index('FrameTime')
data = [r for r in rows[1:] if len(r) > fti and r[fti].replace('.', '', 1).isdigit()]
print(f, 'rows', len(data), 'capture start frame', f0, 'windows', wins)


def col(name, a, b):
    if name not in hdr:
        return None
    i = hdr.index(name)
    v = [float(r[i]) for r in data[a:b] if i < len(r) and r[i]]
    return np.array(v) if v else None


res = {}
for name, fr in wins:
    a = fr - f0 + 150          # skip the 2.5 s settle after the switch (exposure / Lumen)
    b = a + 250
    res[name] = {}
    for c in ['FrameTime', 'GameThreadTime', 'RenderThreadTime', 'GPUTime'] + [h for h in hdr if h.startswith('GPU/')]:
        v = col(c, a, b)
        if v is not None and len(v):
            res[name][c] = float(np.median(v))
for c in ['FrameTime', 'GameThreadTime', 'RenderThreadTime', 'GPUTime']:
    print('%-18s ' % c + '  '.join('%s %.2f' % (n, res[n].get(c, float('nan'))) for n in res))
if len(res) == 2:
    a, b = list(res.values())
    diffs = sorted(((a.get(h, 0) - b.get(h, 0)), h) for h in set(a) | set(b) if h.startswith('GPU/'))
    print('largest GPU differences (visible - hidden):')
    for d, h in diffs[::-1][:10]:
        print('   %-40s %+.3f ms' % (h, d))
