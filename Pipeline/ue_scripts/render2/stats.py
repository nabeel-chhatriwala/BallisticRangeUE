# RENDER2 pixel statistics + side-by-sides.   ~/ai-video/venv/bin/python -I stats.py <tagA> [tagB ...] [--sbs] [--tod t19p00]
#  per still: mean luma, p1/p50/p99 luma, RMS local contrast (luma minus 9x9 box blur), detail (mean |laplacian|),
#  saturation (HSV S mean), rgb mean, shadow (luma<p10) colour cast (b-r) -- higher local contrast/detail = less flat.
import sys, os, glob, numpy as np
from PIL import Image, ImageDraw, ImageFilter
SH = '/mnt/c/Users/confido_employee/ue_shots/render2'
args = [a for a in sys.argv[1:] if not a.startswith('--')]
flags = [a for a in sys.argv[1:] if a.startswith('--')]
tod = next((f.split('=')[1] for f in flags if f.startswith('--tod=')), None)


def stats(f):
    im = np.asarray(Image.open(f).convert('RGB').resize((960, 540), Image.BILINEAR), dtype=np.float32) / 255.
    y = im @ np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)
    yi = Image.fromarray((y * 255).astype(np.uint8))
    blur = np.asarray(yi.filter(ImageFilter.BoxBlur(4)), dtype=np.float32) / 255.
    lc = np.sqrt(np.mean((y - blur) ** 2))
    lap = np.abs(4 * y[1:-1, 1:-1] - y[:-2, 1:-1] - y[2:, 1:-1] - y[1:-1, :-2] - y[1:-1, 2:]).mean()
    mx = im.max(-1); mn = im.min(-1); sat = np.where(mx > 1e-3, (mx - mn) / np.maximum(mx, 1e-3), 0)
    p = np.percentile(y, [1, 10, 50, 90, 99])
    dark = y < p[1]
    cast = (im[dark][:, 2] - im[dark][:, 0]).mean() if dark.any() else 0
    return dict(mean=y.mean(), p1=p[0], p10=p[1], p50=p[2], p90=p[3], p99=p[4], lc=lc, det=lap, sat=sat.mean(), cast=cast,
                rgb=im.reshape(-1, 3).mean(0))


def fmt(n, s):
    return ('%-40s mean %.3f p1 %.3f p10 %.3f p50 %.3f p90 %.3f p99 %.3f | lc %.4f det %.4f sat %.3f shcast %+.3f rgb %.2f %.2f %.2f'
            % (n, s['mean'], s['p1'], s['p10'], s['p50'], s['p90'], s['p99'], s['lc'], s['det'], s['sat'], s['cast'], *s['rgb']))


def views(tag):
    out = {}
    for f in sorted(glob.glob('%s/%s_*.png' % (SH, tag))):
        v = os.path.basename(f)[len(tag) + 1:-4]
        if tod and not v.endswith(tod):
            continue
        out[v] = f
    return out


allv = {t: views(t) for t in args}
keys = sorted(set().union(*[set(v) for v in allv.values()]))
for k in keys:
    for t in args:
        if k in allv[t]:
            print(fmt('%s %s' % (t, k), stats(allv[t][k])))
if '--sbs' in flags and len(args) >= 2:
    W, H = 960, 540
    rows = [k for k in keys if all(k in allv[t] for t in args)]
    out = Image.new('RGB', (W * len(args), H * len(rows)))
    d = ImageDraw.Draw(out)
    for i, k in enumerate(rows):
        for j, t in enumerate(args):
            out.paste(Image.open(allv[t][k]).convert('RGB').resize((W, H)), (j * W, i * H))
            d.text((j * W + 8, i * H + 6), '%s  %s' % (t, k), fill=(255, 255, 0))
    p = '%s/sbs_%s%s.jpg' % (SH, '_vs_'.join(args), ('_' + tod) if tod else '')
    out.save(p, quality=88)
    print('sbs', p)
