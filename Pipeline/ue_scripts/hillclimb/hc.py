"""hc.py -- hill-climb helpers (HC_GRADE agent). Run with ~/ai-video/venv/bin/python -I.
  hc.py score <shot_dir> [--log AGENT "change text"]   per-shot SCORE + gaps, mean; --log appends a row to results.csv
  hc.py sheet <out.jpg> <dirA> [dirB ...]              contact sheet: rows = shots, cols = dirs + CoD refs
  hc.py pair <out.jpg> <dirA> <dirB> [shot ...]        before/after side-by-side (+ 2 CoD refs) per shot
  hc.py gaps <shot_dir>                                 table of signed per-metric gaps per shot (+ mean)
results.csv: timestamp,agent,tag,change,mean,<one column per shot>  (scores: lower = better, 0 = inside all CoD ranges)
"""
import csv, datetime, glob, json, os, sys
import numpy as np
from PIL import Image, ImageDraw
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import score as S
from metrics import load, metrics
SHOTS = list(json.load(open(os.path.join(HERE, 'shots.json'))).keys())
CSV = os.path.join(HERE, 'results.csv')
REFDIR = '/mnt/c/Users/confido_employee/ue_refs/cod'
REFS = ['ambient-occlusion-001-both', 'shadow-map-resolution-002-extra', 'tessellation-001-all', 'anti-aliasing-002-filmic-smaa-t2x',
        'ambient-occlusion-002-both', 'shadow-map-resolution-001-extra', 'anti-aliasing-001-filmic-smaa-t2x']


def shot_score(path):
    m = metrics(load(path)); tot = 0; wt = 0; gaps = {}
    for k, w in S.W.items():
        d, s = S.gap(m[k], k); tot += w * d; wt += w; gaps[k] = s
    return tot / wt, gaps, m


def score_dir(d, quiet=False):
    res = {}
    for sh in SHOTS:
        p = os.path.join(d, sh + '.png')
        if os.path.exists(p):
            res[sh] = shot_score(p)
    mean = float(np.mean([v[0] for v in res.values()])) if res else float('nan')
    if not quiet:
        for sh, (sc, g, m) in res.items():
            print('%-14s %.3f | %s' % (sh, sc, '  '.join('%s %+.2f' % (k, v) for k, v in g.items() if abs(v) > 0.01)))
        print('%-14s %.3f  (%s)' % ('MEAN', mean, d))
    return mean, res


def log(d, agent, change):
    mean, res = score_dir(d, quiet=True)
    new = not os.path.exists(CSV)
    with open(CSV, 'a', newline='') as f:
        w = csv.writer(f)
        if new:
            w.writerow(['timestamp', 'agent', 'tag', 'change', 'mean'] + SHOTS)
        w.writerow([datetime.datetime.now().strftime('%Y-%m-%d %H:%M'), agent, os.path.basename(d.rstrip('/')), change, '%.4f' % mean] +
                   ['%.4f' % res[s][0] if s in res else '' for s in SHOTS])
    return mean


def gaps(d):
    mean, res = score_dir(d, quiet=True)
    keys = list(S.W.keys())
    print('%-14s %6s ' % ('shot', 'score') + ' '.join('%7s' % k[:7] for k in keys))
    acc = np.zeros(len(keys))
    for sh, (sc, g, m) in res.items():
        acc += [g[k] for k in keys]
        print('%-14s %6.3f ' % (sh, sc) + ' '.join('%+7.2f' % g[k] for k in keys))
    print('%-14s %6.3f ' % ('MEAN', mean) + ' '.join('%+7.2f' % (a / max(1, len(res))) for a in acc))
    print('weighted |gap| contribution: ' + ', '.join('%s %.3f' % (k, S.W[k] * abs(a) / max(1, len(res)) / sum(S.W.values()))
                                                    for k, a in sorted(zip(keys, acc), key=lambda x: -S.W[x[0]] * abs(x[1]))[:8]))


def _thumb(p, w, h):
    im = Image.open(p).convert('RGB')
    s = max(w / im.width, h / im.height)
    im = im.resize((int(im.width * s + 0.5), int(im.height * s + 0.5)), Image.LANCZOS)
    x = (im.width - w) // 2; y = (im.height - h) // 2
    return im.crop((x, y, x + w, y + h))


def _label(im, txt):
    d = ImageDraw.Draw(im); d.rectangle((0, 0, 8 + 7 * len(txt), 16), fill=(0, 0, 0)); d.text((4, 2), txt, fill=(255, 255, 0))


def sheet(out, dirs, shots=None, tw=480, th=270, nref=2):
    shots = shots or SHOTS
    cols = len(dirs) + nref
    img = Image.new('RGB', (cols * tw, len(shots) * th), (20, 20, 20))
    for r, sh in enumerate(shots):
        for c, d in enumerate(dirs):
            p = os.path.join(d, sh + '.png')
            if os.path.exists(p):
                t = _thumb(p, tw, th); sc = shot_score(p)[0]
                _label(t, '%s %s %.3f' % (os.path.basename(d.rstrip('/')), sh, sc)); img.paste(t, (c * tw, r * th))
        for j in range(nref):
            ref = REFS[(r * nref + j) % len(REFS)]
            t = _thumb(os.path.join(REFDIR, ref + '.jpg'), tw, th); _label(t, 'CoD ' + ref[:24])
            img.paste(t, ((len(dirs) + j) * tw, r * th))
    img.save(out, quality=88)
    print('sheet', out, img.size)


if __name__ == '__main__':
    a = sys.argv[1:]
    if a[0] == 'score':
        score_dir(a[1])
        if '--log' in a:
            i = a.index('--log'); print('logged mean %.4f' % log(a[1], a[i + 1], a[i + 2]))
    elif a[0] == 'sheet':
        sheet(a[1], a[2:])
    elif a[0] == 'pair':
        sheet(a[1], a[2:4], a[4:] or None, tw=640, th=360, nref=1)
    elif a[0] == 'gaps':
        gaps(a[1])
