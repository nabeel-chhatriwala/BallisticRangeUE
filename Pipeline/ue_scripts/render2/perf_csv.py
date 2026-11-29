# summarize the newest CSV profiler capture(s): python -I perf_csv.py [n_newest] [skip_frames]
import csv, glob, os, sys, numpy as np
csv.field_size_limit(1 << 30)
D = '/mnt/c/Users/confido_employee/AppData/Local/UnrealEngine/5.8/Saved/Profiling/CSV'
n = int(sys.argv[1]) if len(sys.argv) > 1 else 1; skip = int(sys.argv[2]) if len(sys.argv) > 2 else 400
for f in sorted(glob.glob(D + '/*.csv'), key=os.path.getmtime)[-n:]:
    rows = list(csv.reader(open(f, errors='ignore')))
    hdr = rows[0]; fi = hdr.index('FrameTime')
    data = [r for r in rows[1:] if len(r) >= len(hdr) - 1 and r[fi].replace('.', '', 1).isdigit()]
    meta = [r for r in rows if r and r[0].startswith('[HasHeaderRowAtEnd]') or (r and '[tag]' in ' '.join(r))]
    tag = ''
    for r in rows[-3:]:
        if '[tag]' in r: tag = r[r.index('[tag]') + 1]
    data = data[skip:]
    def col(name):
        if name not in hdr: return None
        i = hdr.index(name); return np.array([float(r[i]) for r in data])
    out = []
    for c in ['FrameTime', 'GameThreadTime', 'RenderThreadTime', 'GPUTime', 'GPU/LumenScreenProbeGather', 'GPU/LumenSceneLighting', 'GPU/LumenReflections', 'GPU/ShadowDepths', 'GPU/VolumetricCloudShadow', 'GPU/VolumetricCloud', 'GPU/VolumetricFog']:
        v = col(c)
        if v is not None and len(v): out.append('%s %.2f' % (c, np.median(v)))
    print('%-14s n=%d  %s' % (tag, len(data), ' | '.join(out)))
    gp = sorted([(np.median(col(h)), h) for h in hdr if h.startswith('GPU/') and col(h) is not None and len(col(h))], reverse=True)[:30]
    print('   top GPU:', ', '.join('%s %.2f' % (h[4:], v) for v, h in gp))
