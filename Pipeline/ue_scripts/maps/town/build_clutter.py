# W14 TOWN step 6 (ue-py): Town_Clutter = street furniture for both missions (KIT shared props + TOWN pieces):
# lanterns / avenue poles / wall brackets (town_layout.lamp_spots), the war memorial (stepped granite base + KIT
# memorial x1.6 = the m2 backstop), benches, bins, bollards, planters, cafe sets under the south arcade, bus shelter,
# advertising column, the avenue kiosk, parked cars, utility cabinets, balcony flags on the town hall.
# Everything is checked against the AI corridors (town_layout.CORRIDORS, 3 m wide) and skipped if it would intrude.
import json, math, sys, unreal
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/town')
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/kit')
import townlib as K
import town_layout as T
import kit

L = K.L
CUBE = '/Engine/BasicShapes/Cube'
CYL = '/Engine/BasicShapes/Cylinder'
MD = K.ASSETS + '/Materials/'
F = 'Town/Clutter'
CAT = kit.catalog()['props']
placed = []
skipped = []


def clear_ok(name, x, y, yaw, scale=1.0, margin=0.15, allow=()):
    sx, sy, _ = CAT[name]['size']
    r = 0.5 * math.hypot(sx, sy) * scale
    for cname, pts in T.CORRIDORS.items():
        if cname in allow:
            continue
        for a, b in zip(pts[:-1], pts[1:]):
            if T.seg_dist(x, y, a, b) < T.CORRIDOR_HALF + r * 0.8 + margin:
                return False
    return True


def prop(name, x, y, yaw, folder, z=None, scale=1.0, check=True, allow=()):
    if check and not clear_ok(name, x, y, yaw, scale, allow=allow):
        skipped.append((name, x, y)); return None
    zz = K.gz(x, y) if z is None else z
    a = kit.place_prop(name, [x, y, zz], yaw, F + '/' + folder, scale)
    if a is not None:
        a.tags = list(a.tags) + [K.TAG]
        placed.append((name, x, y))
    return a


def box(x0, x1, y0, y1, z0, z1, mat, label, folder, collision='BlockAll'):
    return K.spawn_mesh(CUBE, (x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2, 0.0, label, F + '/' + folder,
                        ((x1 - x0), (y1 - y0), (z1 - z0)), [MD + mat], collision)


w = K.open_level('Town_Clutter')
K.clear(only_tag=True)
kit.clear_folder('Town')
B = json.load(open(K.DATA + '/buildings.json'))['buildings']

# ------------------------------------------------------------------ lights (fixtures only; the light sources live in
# Town_Light_night, the day preset shows them unlit)
for kind, x, y, yaw in T.lamp_spots():
    ky = yaw + 90.0                  # kit props face local -y: Rz(ky) * (0,-1) = (cos yaw, sin yaw)
    if kind == 'square':
        prop('lamp_post', x, y, ky, 'Lamps', check=False)
    elif kind == 'avenue':
        prop('lamp_led', x, y, ky, 'Lamps', check=False)
    else:
        wy = -20.0 if y < 0 else 44.0
        prop('lantern_wall', x, wy + (0.02 if y < 0 else -0.02), ky, 'Lamps', z=T.LAMP_Z['wall'] - 0.55, check=False)

# ------------------------------------------------------------------ war memorial (34, 15): 3 granite treads + KIT memorial
mx, my = T.MEMORIAL
for i, (hw, z0, z1) in enumerate(((3.0, -0.2, 0.15), (2.6, 0.15, 0.3), (2.2, 0.3, 0.45))):
    box(mx - hw, mx + hw, my - hw, my + hw, z0, z1, 'MI_Town_Stone_Granite', 'Town_Memorial_Tread%d_stone' % i, 'Memorial')
prop('memorial', mx, my, 270.0, 'Memorial', z=0.45, scale=1.6, check=False)
for dx, dy, yaw in ((-4.6, 0, 90), (4.6, 0, 270), (0, -4.6, 0), (0, 4.6, 180)):
    # benches round the memorial, backs to it (bench front = local -y)
    prop('bench', mx + dx, my + dy, yaw, 'Benches')

# ------------------------------------------------------------------ square
for x, y in ((1.5, -16.5), (60.5, -16.5), (1.5, 40.5), (60.5, 40.5), (23.0, 41.0), (39.0, 41.0)):
    prop('planter', x, y, 0, 'Planters')
for x in (10.0, 44.0, 54.0):
    prop('bench', x, 40.6, 180, 'Benches'); prop('bin', x + 1.6, 40.8, 0, 'Bins')
prop('ad_column', T.AD_COLUMN[0], T.AD_COLUMN[1], 0, 'Square', check=False)
prop('drinking_fountain', 9.0, -15.5, 0, 'Square')
# cafe: tables under the south arcade (walk y -23.6 .. -20) and on the square in front, x 30 .. 50
for x in (31.0, 33.6, 36.2, 43.4, 46.0, 48.6):
    prop('cafe_set', x, -21.8, 0, 'Cafe', check=False)
for x in (32.0, 36.5, 44.0, 48.5):
    prop('cafe_set', x, -18.6, 0, 'Cafe'); prop('parasol', x, -18.6, 0, 'Cafe')
prop('planter', 29.0, -18.6, 0, 'Cafe'); prop('planter', 51.5, -18.6, 0, 'Cafe')
# granite bollards: Lime Walk mouth (no vehicles into the park), council lane mouth
for x in (25.6, 26.4, 31.6, 32.4):          # the middle stays open (fair magnetometer tent at (29, 44))
    prop('bollard_granite', x, 44.6, 0, 'Bollards')
for y in (37.0, 39.0, 41.0, 43.0):
    prop('bollard_granite', -2.0, y, 0, 'Bollards')

# ------------------------------------------------------------------ town hall balcony flags (fictional), steps lanterns
th = [b for b in B if b['type'] == 'townhall'][0]
for i, p in enumerate(th['anchors'].get('flagpoles', [])):
    prop('flagpole_wall', p[0], p[1], 0.0, 'TownHall', z=p[2] + 0.9, check=False)

# ------------------------------------------------------------------ Station Avenue
# bus shelter on the south walk (faces the road), kiosk on the island, benches / bins between the trees
prop('bus_shelter', 114.0, 0.3, 180.0, 'Avenue')
prop('sign_blank', 110.8, 3.0, 180.0, 'Avenue')
for x in (90.0, 138.0, 162.0, 182.0):
    prop('bench', x, 0.2, 180.0, 'Benches'); prop('bin', x + 1.8, 0.0, 0, 'Bins')
for x in (84.0, 120.0, 168.0):
    prop('bench', x, 27.8, 0.0, 'Benches')
for x, y in ((96.0, -0.4), (150.0, -0.4), (172.0, 28.4), (88.0, 28.4)):
    prop('utility_cabinet', x, y, 0.0 if y < 0 else 180.0, 'Avenue')
# kiosk (TOWN pieces): 2.4 m square newsstand, timber walls, steel roof, glass hatch toward the square (-X)
kx, ky = T.M6['kiosk']
kz = K.gz(kx, ky)
box(kx - 1.2, kx + 1.2, ky - 1.2, ky + 1.2, kz, kz + 2.4, 'MI_Town_Wood_Panel', 'Town_Kiosk_Body_wood', 'Kiosk')
box(kx - 1.5, kx + 1.5, ky - 1.5, ky + 1.5, kz + 2.4, kz + 2.6, 'MI_Town_Steel_Green', 'Town_Kiosk_Roof_steel', 'Kiosk')
box(kx - 0.35, kx + 0.35, ky - 0.35, ky + 0.35, kz + 2.6, kz + 3.0, 'MI_Town_Steel_Green', 'Town_Kiosk_Lantern_steel', 'Kiosk')
box(kx - 1.24, kx - 1.2, ky - 0.8, ky + 0.8, kz + 1.0, kz + 1.9, 'MI_Town_Glass_ClockFace', 'Town_Kiosk_Hatch_glass', 'Kiosk')
# parked cars: south lane y 5.25, north lane y 22.75 (corridor-checked: the m6 routes cross / run in the lanes)
cars = ['car_sedan', 'car_estate', 'car_sedan', 'van', 'car_estate', 'car_sedan', 'car_suv', 'car_estate']
ci = 0
x = 80.0
while x < 187.0:
    if not (109.0 < x < 119.0):                     # bus stop
        if prop(cars[ci % len(cars)], x, 5.25, 0.0 if ci % 2 else 180.0, 'Cars', z=K.gz(x, 5.25)) is not None:
            ci += 1
    x += 6.2
x = 70.0
while x < 187.0:
    if not (143.0 < x < 157.0):                     # Mill Street mouth
        if prop(cars[(ci + 3) % len(cars)], x, 22.75, 180.0 if ci % 2 else 0.0, 'Cars') is not None:
            ci += 1
    x += 6.2
# the m6 parked car bg1 stops behind (research (136, 27) -> parking lane)
bx, by = T.M6['parked_car_bg1']
prop('car_estate', bx, by, 0.0, 'Cars', check=False)
# Mill Street: a few cars on the east side
for y in (66.0, 74.0, 96.0):
    prop('car_sedan', 151.8, y, 90.0, 'Cars')
# station forecourt: benches, bollards along the drop-off loop
for y in (-12.0, 30.0, 36.0):
    prop('bench', 226.0, y, 90.0, 'Benches')
for y in (-4.0, -1.0, 2.0, 26.0, 29.0, 32.0):
    prop('bollard_steel', 214.6, y, 0.0, 'Bollards')
# Lime Walk / park
for y in (56.0, 76.0, 96.0, 116.0):
    prop('bench', 26.0, y, 90.0, 'Benches'); prop('bench', 32.0, y + 5.0, 270.0, 'Benches')
prop('bin', 26.2, 60.0, 0, 'Bins'); prop('bin', 31.8, 85.0, 0, 'Bins')

K.save_level('Town_Clutter')
L('TOWNC placed %d skipped %d %s' % (len(placed), len(skipped), skipped[:30]))
L('TOWNC_DONE')
