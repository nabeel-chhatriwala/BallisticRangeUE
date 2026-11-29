# pixel statistics + chart cards + side-by-sides for polish stills.  python -I analyze.py <tag> [tag2 ...]
import sys, json, os, numpy as np
from PIL import Image
SH = '/mnt/c/Users/confido_employee/ue_shots/polish'
GD = '/mnt/c/Users/confido_employee/AppData/Local/Temp/brshots/L'
GMAP = {'t19p00': 't19', 't12p50': 't12.5', 't6p90': 't6.9'}
VIEWS = ['chart', 'bench', 'standing', 'lawn', 'aerial', 'shedin']

def stats(f):
    im = np.asarray(Image.open(f).convert('RGB').resize((960, 540)), dtype=np.float32) / 255.
    y = im @ np.array([0.2126, 0.7152, 0.0722])
    mx = im.max(-1); mn = im.min(-1); sat = np.where(mx > 1e-3, (mx - mn) / np.maximum(mx, 1e-3), 0)
    p = np.percentile(y, [5, 50, 95, 99.5])
    return [y.mean(), *p, sat.mean(), *im.reshape(-1, 3).mean(0)]

def fmt(n, s):
    return '%-34s mean %.3f p5 %.3f p50 %.3f p95 %.3f p99.5 %.3f sat %.3f rgb %.2f %.2f %.2f' % (n, *s)

def godot_cards():
    im = np.asarray(Image.open(GD + '/e4_chart_t19.jpg').convert('RGB')) / 255.
    out = {}
    for n, (x, y) in {'shade.black': (612, 535), 'shade.grey': (696, 540), 'shade.white': (785, 540), 'sun.black': (1128, 535), 'sun.grey': (1222, 540), 'sun.white': (1323, 545)}.items():
        out[n] = im[y - 15:y + 15, x - 15:x + 15].reshape(-1, 3).mean(0)
    return out

def ue_cards(tag, tod):
    j = json.load(open(SH + '/%s_chart.json' % tag))
    out = {}
    for path, cards in j.items():
        if tod not in path: continue
        f = SH + '/' + os.path.basename(path)
        im = np.asarray(Image.open(f).convert('RGB')) / 255.
        for lb, px, py, sz in cards:
            r = max(2, int(sz * 0.3)); x = int(px); y = int(py)
            out[lb] = im[y - r:y + r, x - r:x + r].reshape(-1, 3).mean(0)
    return out

def sbs(tag, tod):
    rows = []
    for v in VIEWS:
        g = '%s/e4_%s_%s.jpg' % (GD, v, GMAP[tod]); u = '%s/%s_%s_%s.png' % (SH, tag, v, tod)
        if os.path.exists(g) and os.path.exists(u): rows.append((g, u))
    W, H = 800, 450
    out = Image.new('RGB', (2 * W, len(rows) * H))
    for i, (g, u) in enumerate(rows):
        out.paste(Image.open(g).convert('RGB').resize((W, H)), (0, i * H)); out.paste(Image.open(u).convert('RGB').resize((W, H)), (W, i * H))
    p = '%s/sbs_godot_vs_%s_%s.jpg' % (SH, tag, tod); out.save(p, quality=87); return p

tags = sys.argv[1:]
for tod in ('t19p00', 't12p50'):
    print('==== tod', tod)
    gc = godot_cards() if tod == 't19p00' else None
    for v in VIEWS:
        g = '%s/e4_%s_%s.jpg' % (GD, v, GMAP[tod])
        if os.path.exists(g): print(fmt('godot ' + v, stats(g)))
        for t in tags:
            u = '%s/%s_%s_%s.png' % (SH, t, v, tod)
            if os.path.exists(u): print(fmt(t + ' ' + v, stats(u)))
    for t in tags:
        try:
            uc = ue_cards(t, tod)
        except Exception as e:
            continue
        for k in sorted(uc):
            gs = ' godot %s' % np.round(gc[k], 3) if gc is not None and k in gc else ''
            print('  card %-12s %-8s %s luma %.3f%s' % (k, t, np.round(uc[k], 3), uc[k] @ [0.2126, 0.7152, 0.0722], gs))
        print('  sbs', sbs(t, tod))
