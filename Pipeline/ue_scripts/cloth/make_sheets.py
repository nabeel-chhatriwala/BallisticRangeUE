# W9 MHCLOTH: before/after contact sheets from a shots3 run.  python -I make_sheets.py <out dir> <dest dir>
import sys, os
from PIL import Image, ImageDraw
src, dst = sys.argv[1], sys.argv[2]
os.makedirs(dst, exist_ok=True)
ids = ['m01', 'f01', 'f03', 'm04', 'm02', 'f02', 'm03']
lab = {'m01': 'm01h casual: jersey tee + denim', 'f01': 'f01h: jersey tee + wool herringbone', 'f03': 'f03h: olive tee + canvas cargo + suede boots',
       'm04': 'm04h: pique polo + canvas cargo + leather', 'm02': 'm02: canvas jacket + denim', 'f02': 'f02: wool rib sweater + herringbone',
       'm03': 'm03: denim overall + jersey'}
cams = ['1m', '3m', 'chest', 'thigh', 'shoe', 'back']
W, H = 480, 270
for v in ids:
    sheet = Image.new('RGB', (W * len(cams), H * 2 + 24), (16, 16, 16)); d = ImageDraw.Draw(sheet)
    d.text((6, 4), '%s   top: BEFORE (shipped)   bottom: AFTER (MHCLOTH)' % lab[v], fill=(255, 255, 255))
    for j, c in enumerate(cams):
        for r, tag in enumerate(('before', 'after')):
            f = os.path.join(src, '%s_%s_%s.png' % (tag, v, c))
            if os.path.exists(f):
                sheet.paste(Image.open(f).convert('RGB').resize((W, H), Image.LANCZOS), (j * W, 24 + r * H))
            d.text((j * W + 6, 28 + r * H), '%s %s' % (tag, c), fill=(255, 255, 0))
    sheet.save(os.path.join(dst, 'sheet_%s.jpg' % v), quality=88)
# overview: 3 m after/before for all
sheet = Image.new('RGB', (W * len(ids), H * 2 + 24), (16, 16, 16)); d = ImageDraw.Draw(sheet)
d.text((6, 4), 'all variants at 3 m, top BEFORE / bottom AFTER', fill=(255, 255, 255))
for j, v in enumerate(ids):
    for r, tag in enumerate(('before', 'after')):
        f = os.path.join(src, '%s_%s_3m.png' % (tag, v))
        if os.path.exists(f):
            sheet.paste(Image.open(f).convert('RGB').resize((W, H), Image.LANCZOS), (j * W, 24 + r * H))
        d.text((j * W + 6, 28 + r * H), '%s %s' % (tag, v), fill=(255, 255, 0))
sheet.save(os.path.join(dst, 'sheet_all_3m.jpg'), quality=88)
print('sheets written to', dst)
