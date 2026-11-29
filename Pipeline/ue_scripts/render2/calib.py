# chart card + view stats for look2 tags (correct-encoding stills).  python -I calib.py tag1 tag2 ...
import json, sys, glob, os, numpy as np
from PIL import Image
D = '/mnt/c/Users/confido_employee/ue_shots/render2'
for t in sys.argv[1:]:
    try:
        j = json.load(open('%s/%s_chart.json' % (D, t)))
        for path, cards in j.items():
            im = np.asarray(Image.open(D + '/' + path.split('/')[-1]).convert('RGB')) / 255.
            out = []
            for lb, px, py, sz in cards:
                r = max(2, int(sz * 0.3)); x = int(px); y = int(py)
                out.append('%s %.2f' % (lb, im[y - r:y + r, x - r:x + r].reshape(-1, 3).mean(0) @ [.2126, .7152, .0722]))
            print(t, ' | '.join(out), '   (godot t19: sun .60/.93, shade grey .33)')
    except Exception as e:
        pass
    for f in sorted(glob.glob('%s/%s_*.png' % (D, t))):
        if '_chart_' in f: continue
        im = np.asarray(Image.open(f).convert('RGB').resize((960, 540)), dtype=np.float32) / 255.; y = im @ [.2126, .7152, .0722]
        mx = im.max(-1); mn = im.min(-1); sat = np.where(mx > 1e-3, (mx - mn) / np.maximum(mx, 1e-3), 0).mean()
        print('   %-34s mean %.3f p10 %.3f p50 %.3f p90 %.3f p99 %.3f sat %.3f' % (os.path.basename(f)[:-4], y.mean(), *np.percentile(y, [10, 50, 90, 99]), sat))
