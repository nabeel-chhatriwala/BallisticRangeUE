# W14 TOWN: top-down plan of Vellmont (PIL) -> wave14/town/shots/plan.png: streets, kit footprints, corridors, trees,
# lamps, m2 / m6 points. Pure python (+PIL); used as phase-2 reference.
import os, sys
from PIL import Image, ImageDraw, ImageFont
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import town_layout as T
import town_buildings as TB

X0, X1, Y0, Y1, S = -75.0, 250.0, -80.0, 140.0, 6.0      # metres, px per m
W, H = int((X1 - X0) * S), int((Y1 - Y0) * S)
im = Image.new('RGB', (W, H), (200, 214, 180))
d = ImageDraw.Draw(im)
f = ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf', 18)
fb = ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf', 22)


def P(x, y):
    return ((x - X0) * S, (Y1 - y) * S)        # +y up in the image


def rect(x0, x1, y0, y1, **kw):
    a, b = P(x0, y1), P(x1, y0)
    d.rectangle([a, b], **kw)


COL = {'setts': (170, 165, 160), 'setts_small': (160, 150, 140), 'slabs': (195, 192, 185), 'asphalt': (90, 90, 95),
       'gravel': (150, 140, 120)}
for name, x0, x1, y0, y1, layer, z in T.STREETS:
    rect(x0, x1, y0, y1, fill=COL.get(layer, (120, 120, 120)))
rect(*T.LIME_PARK, fill=(120, 170, 100))
specs, fill = TB.plan()
for s in specs:
    fp, b = TB.footprint(s)
    xs = [p[0] for p in fp]; ys = [p[1] for p in fp]
    c = (110, 80, 70) if s['_seg'] == 'massing' else ((150, 120, 200) if s['_seg'] == 'civic' else (205, 160, 120))
    rect(min(xs), max(xs), min(ys), max(ys), fill=c, outline=(40, 30, 30))
    if s['_seg'] != 'massing':
        cx, cy = P(sum(xs) / 4, sum(ys) / 4)
        d.text((cx - 8, cy - 8), s['type'] if s['type'] in 'ABCDEF' else '', font=f, fill=(30, 30, 30))
for k, x, y in T.tree_spots():
    a, b = P(x - 2.5, y + 2.5), P(x + 2.5, y - 2.5)
    d.ellipse([a, b], fill=(60, 120, 50))
for k, x, y, yaw in T.lamp_spots():
    a, b = P(x - 0.6, y + 0.6), P(x + 0.6, y - 0.6)
    d.ellipse([a, b], fill=(255, 200, 40), outline=(0, 0, 0))
for name, pts in T.CORRIDORS.items():
    col = (230, 60, 60) if name.startswith('m6') else (40, 90, 230)
    d.line([P(*p) for p in pts], fill=col, width=int(T.CORRIDOR_HALF * 2 * S * 0.35))
    d.line([P(*p) for p in pts], fill=(255, 255, 255), width=2)
pts = {'T0': (0, 0), 'memorial': T.MEMORIAL, 'ad column': T.AD_COLUMN, 'kiosk': T.M6['kiosk'], 'clock tower': T.CLOCK_TOWER[:2],
       'station clock': (229.6, 14), 'bandstand': T.M2['bandstand'], 'press riser': T.M2['press_riser'],
       'sat truck': T.M6['sat_truck'], 'delivery van': T.M6['delivery_van'], 'ISD van 1': T.M6['isd_vans'][0],
       'ISD van 2': T.M6['isd_vans'][1], 'Morrow car': T.M6['morrow_car'], 'bg1 car': T.M6['parked_car_bg1'],
       'SUV1': T.M2['suv1'], 'gunman': T.M2['gunman'], 'Varga (m6)': (-6, 14), 'first aid': T.M2['first_aid']}
for n, (x, y) in pts.items():
    a, b = P(x - 1.0, y + 1.0), P(x + 1.0, y - 1.0)
    d.ellipse([a, b], fill=(255, 0, 255), outline=(0, 0, 0))
    q = P(x + 1.2, y + 1.2)
    d.text(q, n, font=f, fill=(0, 0, 0))
for n, (x, y) in {'MARKET SQUARE': (8, 22), 'STATION AVENUE': (96, 8.5), 'MILL ST': (148, 100), 'BELL LANE': (-62, -15),
                  'COUNCIL LANE': (-62, 38), 'LIME WALK': (36, 100), 'TOWN HALL': (-26, 18), 'STATION': (231, 40)}.items():
    d.text(P(x, y), n, font=fb, fill=(20, 20, 60))
for gx in range(-60, 251, 20):
    d.text(P(gx, Y0 + 3), str(gx), font=f, fill=(0, 0, 0)); d.line([P(gx, Y0), P(gx, Y0 + 2)], fill=(0, 0, 0), width=2)
for gy in range(-60, 141, 20):
    d.text(P(X0 + 1, gy), str(gy), font=f, fill=(0, 0, 0))
out = os.path.expanduser('~/.cache/ue_destruction/wave14/town/shots/plan.png')
im.save(out)
print(out, im.size)
