# W14 TOWN: fictional printed matter (PIL) -> data/notice.png (curfew notice), data/fair_poster.png (Veterans' Day fair).
# All names invented (Vellmont, Interim Security Directorate); no real brands, flags or places.
import os
from PIL import Image, ImageDraw, ImageFont
HERE = os.path.dirname(os.path.abspath(__file__))
D = os.path.join(HERE, 'data')


def font(sz, bold=False):
    for p in (['/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf', '/usr/share/fonts/truetype/dejavu/DejaVuSerif-Bold.ttf'] if bold else
              ['/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf', '/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf']) + \
             ['/mnt/c/Windows/Fonts/arialbd.ttf' if bold else '/mnt/c/Windows/Fonts/arial.ttf']:
        if os.path.exists(p):
            return ImageFont.truetype(p, sz)
    return ImageFont.load_default()


def centred(d, y, text, f, fill, W):
    w = d.textlength(text, font=f)
    d.text(((W - w) / 2, y), text, font=f, fill=fill)


# curfew notice 512 x 724 (A-series portrait)
W, H = 512, 724
im = Image.new('RGB', (W, H), (236, 232, 220))
d = ImageDraw.Draw(im)
d.rectangle([14, 14, W - 15, H - 15], outline=(30, 30, 30), width=5)
d.rectangle([14, 14, W - 15, 120], fill=(25, 25, 28))
centred(d, 34, 'PUBLIC NOTICE', font(54, True), (240, 240, 235), W)
centred(d, 150, 'CURFEW', font(92, True), (150, 20, 20), W)
centred(d, 262, '22:00 - 06:00', font(56, True), (20, 20, 20), W)
y = 336
for line in ('By order of the', 'Interim Security Directorate', 'Order No. 9 - Vellmont District', '',
             'All persons are to remain indoors.', 'Gatherings are prohibited.', 'Vehicles will be stopped.', '',
             'Violations will be prosecuted', 'under the Emergency Article.'):
    centred(d, y, line, font(24, line.startswith('Interim')), (25, 25, 25), W); y += 30
d.ellipse([W / 2 - 34, H - 96, W / 2 + 34, H - 28], outline=(25, 25, 25), width=4)
centred(d, H - 80, 'ISD', font(28, True), (25, 25, 25), W)
im.save(os.path.join(D, 'notice.png'))

# fair poster 512 x 724
im = Image.new('RGB', (W, H), (28, 52, 96))
d = ImageDraw.Draw(im)
d.rectangle([0, 0, W, 180], fill=(196, 150, 50))
centred(d, 34, "VETERANS' DAY", font(50, True), (28, 32, 48), W)
centred(d, 104, 'FAIR', font(64, True), (28, 32, 48), W)
for i in range(9):                      # bunting row
    x = 20 + i * 54
    d.polygon([(x, 196), (x + 44, 196), (x + 22, 236)], fill=[(190, 40, 40), (240, 235, 220), (200, 160, 60)][i % 3])
y = 270
for line, sz, b in (('Market Square, Vellmont', 34, True), ('Saturday from 9:00', 30, False), ('', 20, False),
                    ('Brass band at the bandstand', 26, False), ('Wreath-laying at the memorial 10:00', 26, False),
                    ('Stalls - Food - Music', 26, False), ('', 20, False), ('Vellmont Veterans Association', 26, True)):
    centred(d, y, line, font(sz, b), (236, 232, 220), W); y += sz + 14
d.rectangle([40, H - 120, W - 40, H - 60], fill=(196, 150, 50))
centred(d, H - 108, 'ADMISSION FREE', font(34, True), (28, 32, 48), W)
im.save(os.path.join(D, 'fair_poster.png'))
print('posters ok')
