# W14 TOWN: Vellmont layout, the single source of truth for every build step (numpy prep, Blender, UE).
# Pure Python (no unreal import). World metres, post T0 = world origin, +X into the square / down Station Avenue,
# +Y to the right of T0 ("north" in the research sketches), z = height above the square (square level = 0).
# Research: ~/.cache/ue_destruction/wave14/research/map_concepts.md sections 4 (m2, m6) and 6 (Map B).

# ----------------------------------------------------------------------------------------------- landscape frame
LS_SIZE = 1017                 # verts per side (8 x 8 components of 127 quads) -> 1016 quads = RT_BRTerrain_MaskNear
LS_QUAD = 0.5                  # m
LS_ORIGIN = (-150.0, -242.0)   # m, vertex (0, 0)
LS_EXTENT = LS_QUAD * (LS_SIZE - 1)   # 508 m
LS_ZSCALE = 50.0               # landscape actor scale Z (cm units): 1 height unit = 50/128 cm, range +-128 m
SPLAT_RES = 2048               # splat texels over LS_EXTENT (0.248 m)
ROAD_DROP = 0.14               # carriageway below the sidewalks (kerb face ~10 cm visible)

# landscape layers (texture-array slices); the splat maps hold one weight per layer
LAYERS = ['grass', 'lawn', 'dirt', 'gravel', 'setts', 'asphalt', 'slabs', 'setts_small']
L = {n: i for i, n in enumerate(LAYERS)}
# world tiling (m per texture repeat), per layer
TILE_M = {'grass': 3.0, 'lawn': 2.5, 'dirt': 3.0, 'gravel': 2.5, 'setts': 2.4, 'asphalt': 3.0, 'slabs': 2.0, 'setts_small': 1.6}

# ----------------------------------------------------------------------------------------------- posts
POSTS = {'T0': (0.0, 0.0, 0.0)}

# ----------------------------------------------------------------------------------------------- zones
SQUARE = (-4.0, 64.0, -20.0, 44.0)          # x0, x1, y0, y1  (granite setts, flush, flat)
TOWNHALL = (-28.0, -4.0, -8.0, 36.0)        # footprint; front (arcade) faces +X at x = -4
TOWNHALL_STEPS = (-4.0, -2.8, -4.0, 32.0)   # 3 treads of 0.4 m, rise 0.15 each (static mesh, Structures)
CLOCK_TOWER = (-16.0, 14.0, 7.0, 38.0)      # centre x, y, side, height to the spire tip
BALCONY = (-4.0, 14.0, 5.0)                 # above the main door
MEMORIAL = (34.0, 15.0)                     # obelisk 9 m on a 4 x 4 x 2.2 m plinth with 3 steps
AD_COLUMN = (20.0, -12.0)                   # diameter 1.3 m, 3.5 m tall

# streets: name -> (x0, x1, y0, y1, layer, z)  (rectangles; later entries win)
STREETS = [
    ('bell_lane',      -70.0,  -4.0, -20.0,  -8.0, 'setts_small', 0.0),
    ('council_lane',   -70.0,  -4.0,  36.0,  44.0, 'setts_small', 0.0),
    ('back_west',      -44.0, -28.0, -20.0,  44.0, 'setts_small', 0.0),   # lane behind the town hall
    ('south_back',     -70.0,  80.0, -42.0, -34.0, 'setts_small', 0.0),   # service lane behind the south row
    ('square',          -4.0,  64.0, -20.0,  44.0, 'setts', 0.0),
    ('lime_walk',       25.0,  33.0,  44.0, 130.0, 'setts_small', 0.0),
    ('avenue_sw_s',     64.0, 190.0,  -1.0,   4.0, 'slabs', 0.0),
    ('avenue_sw_n',     64.0, 190.0,  24.0,  29.0, 'slabs', 0.0),
    ('avenue_road',     64.0, 190.0,   4.0,  24.0, 'asphalt', -ROAD_DROP),
    ('corner_lot', 124.0, 144.0, 29.0, 42.0, 'setts_small', 0.0),
    ('kiosk_island',   125.0, 145.0,  15.5,  20.5, 'slabs', 0.0),
    ('mill_sw_w',      144.0, 147.0,  29.0, 140.0, 'slabs', 0.0),
    ('mill_sw_e',      153.0, 156.0,  29.0, 140.0, 'slabs', 0.0),
    ('mill_road',      147.0, 153.0,  24.0, 140.0, 'asphalt', -ROAD_DROP),
    ('forecourt',      190.0, 230.0, -16.0,  44.0, 'setts', 0.0),
    ('forecourt_road', 190.0, 214.0,   6.5,  21.5, 'asphalt', -ROAD_DROP),
    ('station_apron',  230.0, 256.0, -40.0,  68.0, 'slabs', 0.0),
    ('tracks',         256.0, 300.0, -85.0, 150.0, 'gravel', -0.3),
]
# the avenue carriageway ramps up to the square over x 64..66 (raised table, no kerb across the road)
ROAD_RAMPS = [(64.0, 66.0, 4.0, 24.0)]
# kerb lines: (x0, y0, x1, y1, side) — side: +1 = the road is on the +normal side (left-hand normal of the direction)
KERBS = [
    (66.0, 4.0, 190.0, 4.0),        # south kerb of the avenue (road at y > 4)
    (66.0, 24.0, 144.0, 24.0),      # north kerb, west of Mill Street
    (156.0, 24.0, 190.0, 24.0),     # north kerb, east of Mill Street
    (125.0, 15.5, 145.0, 15.5), (125.0, 20.5, 145.0, 20.5), (125.0, 15.5, 125.0, 20.5), (145.0, 15.5, 145.0, 20.5),   # island
    (147.0, 24.0, 147.0, 140.0), (153.0, 24.0, 153.0, 140.0),   # Mill Street
    (190.0, 6.5, 214.0, 6.5), (190.0, 21.5, 214.0, 21.5), (214.0, 6.5, 214.0, 21.5),   # forecourt drop-off loop
    (190.0, 4.0, 190.0, 6.5), (190.0, 21.5, 190.0, 24.0),
]
LIME_PARK = (0.0, 72.0, 62.0, 130.0)        # lawn park at the top of Lime Walk
TOWN_CORE = (-75.0, 300.0, -85.0, 150.0)    # flat core (z 0 outside the streets above); hills rise outside it

# ----------------------------------------------------------------------------------------------- building rows
# Each segment is a straight run of kit buildings sharing party walls. start -> end runs along the buildings' local +x
# (kit frame), 'face' = outward facade normal (toward the street). 'types' are placed in order from 'start'; the bay counts
# are solved (town_buildings.py) so the run fills start..end (tolerance 'over' m past the end, else a filler wall).
# corner D houses: 'corner' left = the side at 'start', right = the side at 'end' gets windows.
SEGMENTS = [
    # the square (arcaded, 3-4 storeys)
    dict(name='sq_south', closed=True, start=(64.0, -20.0), end=(-4.0, -20.0), face=(0, 1), depth=14.0, arcade=True, storeys=(3, 4),
         types=['C', 'B', 'A', 'C', 'B', 'C'], roofs=['gable', 'hip', 'gable', 'gable', 'hip', 'gable']),
    dict(name='sq_north_w', start=(-4.0, 44.0), end=(25.0, 44.0), face=(0, -1), depth=14.0, arcade=True, storeys=(3, 4),
         types=['C', 'B', 'D'], roofs=['gable', 'hip', 'hip'], corner_end='right'),
    dict(name='sq_north_e', start=(33.0, 44.0), end=(64.0, 44.0), face=(0, -1), depth=14.0, arcade=True, storeys=(3, 4),
         types=['D', 'C', 'B'], roofs=['hip', 'gable', 'hip'], corner_start='left'),
    dict(name='sq_east_s', align='end', start=(64.0, -0.8), end=(64.0, -20.0), face=(-1, 0), depth=14.0, arcade=True, storeys=(3, 4),
         types=['D', 'B'], roofs=['hip', 'gable'], corner_start='left'),
    dict(name='sq_east_n', start=(64.0, 44.0), end=(64.0, 28.8), face=(-1, 0), depth=14.0, arcade=True, storeys=(3, 4),
         types=['C', 'D'], roofs=['gable', 'hip'], corner_end='right'),
    # lanes beside the town hall (2-3 storeys)
    dict(name='bell_south', start=(-4.0, -20.0), end=(-70.0, -20.0), face=(0, 1), depth=14.0, storeys=(2, 3),
         types=['B', 'A', 'E', 'A', 'B', 'E'], roofs=['hip', 'gable', 'gable', 'gable', 'hip', 'gable']),
    dict(name='council_north', align='end', start=(-70.0, 44.0), end=(-4.0, 44.0), face=(0, -1), depth=14.0, storeys=(2, 3),
         types=['A', 'E', 'B', 'A', 'E', 'B'], roofs=['gable', 'gable', 'hip', 'gable', 'gable', 'hip']),
    # Station Avenue (2-3 storeys, a few 1960s infills)
    dict(name='av_south', align='end', start=(190.0, -1.0), end=(78.0, -1.0), face=(0, 1), depth=13.0, storeys=(2, 3),
         types=['D', 'E', 'F', 'E', 'B', 'E', 'E', 'F', 'E', 'B', 'E', 'E'],
         roofs=['hip', 'gable', 'flat', 'gable', 'hip', 'gable', 'gable', 'flat', 'gable', 'hip', 'gable', 'gable'], corner_start='left'),
    dict(name='av_north_w', start=(78.0, 29.0), end=(124.0, 29.0), face=(0, -1), depth=13.0, storeys=(2, 3),
         types=['E', 'B', 'F', 'E', 'D'], roofs=['gable', 'hip', 'flat', 'gable', 'hip'], corner_end='right'),
    dict(name='av_north_e', start=(156.0, 29.0), end=(190.0, 29.0), face=(0, -1), depth=13.0, storeys=(2, 3),
         types=['D', 'E', 'E', 'D'], roofs=['hip', 'gable', 'gable', 'hip'], corner_start='left', corner_end='right'),
    # Mill Street (north of the avenue; the corner lot x 124..144, y 29..42 stays open for the m6 Morrow / bg paths)
    dict(name='mill_w', start=(144.0, 42.0), end=(144.0, 62.0), face=(1, 0), depth=10.0, storeys=(3, 3),
         types=['D', 'E'], roofs=['hip', 'gable'], corner_start='left'),
    dict(name='mill_e', start=(156.0, 62.0), end=(156.0, 42.0), face=(-1, 0), depth=10.0, storeys=(2, 3),
         types=['E', 'B'], roofs=['gable', 'hip']),
]
CORNER_LOT = (124.0, 144.0, 29.0, 42.0)
# roof massing blocks behind the rows (x0, x1, y0, y1, storeys): fill the skyline, never seen up close
MASSING = [
    (-68.0, -46.0, -70.0, -44.0, 3), (-44.0, -16.0, -72.0, -44.0, 4), (-14.0, 14.0, -70.0, -44.0, 3), (16.0, 44.0, -74.0, -44.0, 4),
    (46.0, 78.0, -70.0, -44.0, 3), (82.0, 120.0, -45.0, -18.0, 3), (124.0, 160.0, -48.0, -18.0, 2), (164.0, 188.0, -46.0, -18.0, 3),
    (-68.0, -48.0, -6.0, 30.0, 3), (-68.0, -40.0, 62.0, 90.0, 3), (-36.0, -6.0, 62.0, 92.0, 4), (80.0, 108.0, 47.0, 72.0, 3),
    (108.0, 132.0, 47.0, 70.0, 2), (168.0, 188.0, 50.0, 74.0, 3), (80.0, 140.0, 80.0, 104.0, 2),
    (64.6, 77.4, -33.4, -20.6, 3), (64.6, 77.4, 44.6, 57.4, 3),
]
STATION = dict(x0=230.0, x1=244.0, y0=-6.0, y1=34.0, face=(-1, 0), clock=(229.6, 14.0, 13.5))   # 40 x 14 m facade block

# ----------------------------------------------------------------------------------------------- m2 / m6 reference points
# (from the mission files and the research; phase 2 retunes the missions on these)
M2 = {
    'P2_player': (2.5, -2.0), 'varga_podium': (3.6, 2.76), 'hollis': (3.13, 3.97), 'gunman': (10.7, 2.18), 'decoy': (9.46, 6.9),
    'rope_line': [(10.69, -1.57), (10.38, 0.26), (9.67, 1.98), (8.59, 3.49), (7.2, 4.72)],
    'evac': [(2.0, -6.0), (-8.0, -14.0)], 'suv1': (-11.0, -14.0), 'suv2': (-19.0, -14.0), 'police_van': (-27.0, -14.0),
    'bbq_canopy': (5.1, 10.23), 'press_riser': (18.0, -4.0), 'bandstand': (14.0, 30.0), 'first_aid': (50.0, -16.0),
    'magnetometers': [(64.0, 14.0), (29.0, 44.0)], 'stalls_x': (12.0, 56.0), 'stalls_y': (-16.0, -10.0),
}
M6 = {
    'cover_jersey': [(1.0, -1.7), (1.0, 1.7)], 'sat_truck': (-1.0, -13.0), 'isd_vans': [(100.0, 18.0), (106.0, 27.6)],   # dress vans; mission isd_car2 is (106, 28) (kept; 0.4 m off the north facade)
    'spawns': {'isd1': (97.0, 16.0), 'isd2': (98.5, 21.0), 'isd3': (103.5, 26.0), 'isd4': (101.0, 27.2), 'crd1': (96.0, 10.0), 'crd2': (99.0, 13.0)},  # isd4 was (101, 30) = inside the north row; 27.2 keeps 1.5 m off the shutters

    'isd_stops': [(58.0, 12.0), (62.0, 19.5), (54.0, 32.0), (66.0, 16.0)], 'crd_stops': [(64.0, 4.0), (70.0, 6.0)],
    'delivery_van': (60.0, 1.0), 'morrow_car': (150.0, 34.0), 'kiosk': (135.0, 18.0), 'parked_car_bg1': (133.2, 22.75),
    'morrow_path': [(147.0, 34.0), (120.0, 20.0), (104.0, 14.2), (95.0, 14.0), (40.0, 10.0)],   # (104, 14.2) keeps 1.5 m off ISD van 1
    'bg1_path': [(146.0, 30.0), (138.0, 25.0)], 'bg2_path': [(147.0, 38.0), (140.0, 34.0), (137.0, 20.0)],
}

# AI corridors (3 m wide, flat, no bollards): polylines in world metres; the clutter/props steps keep them clear
CORRIDORS = {
    'm2_rope_and_evac': [(9.6, -0.2), (7.5, -4.0), (2.0, -6.0), (2.0, -7.0), (-8.0, -14.0)],
    'm2_rope_walk': [(3.75, 3.66), (6.69, 3.98), (8.76, 1.76), (9.58, -0.23)],
    'm2_decoy': [(6.54, 5.59), (8.16, 6.72), (9.46, 6.9)],
    'm6_isd1': [(97.0, 16.0), (58.0, 12.0)], 'm6_isd2': [(98.5, 21.0), (62.0, 19.5)],
    'm6_isd3': [(103.5, 26.0), (102.0, 21.8), (72.0, 21.8), (54.0, 32.0)], 'm6_isd4': [(101.0, 27.2), (99.0, 22.5), (66.0, 16.0)],
    'm6_crd1': [(96.0, 10.0), (64.0, 4.0)], 'm6_crd2': [(99.0, 13.0), (70.0, 6.0)],
    'm6_morrow': M6['morrow_path'], 'm6_bg1': M6['bg1_path'], 'm6_bg2': M6['bg2_path'],
}
CORRIDOR_HALF = 1.5


def seg_dist(px, py, a, b):
    ax, ay = a; bx, by = b
    dx, dy = bx - ax, by - ay
    t = 0.0 if dx == dy == 0 else max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy)))
    return ((px - ax - t * dx) ** 2 + (py - ay - t * dy) ** 2) ** 0.5


def in_corridor(x, y, margin=0.0):
    """True if (x, y) lies inside any AI corridor (+ margin metres)."""
    for pts in CORRIDORS.values():
        for a, b in zip(pts[:-1], pts[1:]):
            if seg_dist(x, y, a, b) < CORRIDOR_HALF + margin:
                return True
    return False


def street_z(x, y):
    """Design ground height (m) at a point inside the town core (before the hills)."""
    z = 0.0
    for name, x0, x1, y0, y1, layer, zz in STREETS:
        if x0 <= x <= x1 and y0 <= y <= y1:
            z = zz
    for x0, x1, y0, y1 in ROAD_RAMPS:
        if x0 <= x <= x1 and y0 <= y <= y1 and z < 0:
            t = (x - x0) / (x1 - x0)
            z = -ROAD_DROP * t
    return z


# avenue / Lime Walk / park trees (lime = existing broadleaf assets): (x, y)
def tree_spots():
    out = []
    x = 72.0
    while x < 188.0:
        if not (122.0 < x < 148.0):          # kiosk island + Mill Street mouth stay open
            out.append(('avenue', x, 2.6))
        # north row: open from x 86 to 160 = the T0 sight lines to the ISD vans / spawns, the kiosk, the bg1 car and
        # the Mill Street mouth all cross y 25.4 between x 94 and 124 (plus the Mill mouth itself)
        if not (86.0 < x + 6.0 < 160.0) and x + 6.0 < 188.0:
            out.append(('avenue', x + 6.0, 25.4))
        x += 12.0
    y = 62.0                                   # Lime Walk north of the square's north row (rows end at y 58)
    while y < 128.0:
        out.append(('limewalk', 24.0, y)); out.append(('limewalk', 34.0, y + 5.0))
        y += 10.0
    import random
    r = random.Random(14)
    for i in range(14):
        px = r.uniform(LIME_PARK[0] + 4, LIME_PARK[1] - 4); py = r.uniform(LIME_PARK[2] + 4, LIME_PARK[3] - 4)
        if abs(px - 29.0) > 8:
            out.append(('park', px, py))
    return out


# street lights: (kind, x, y, yaw). kinds: 'square' cast-iron post lantern (lamp at 3.9 m), 'avenue' slim pole (lamp at
# 7.0 m, arm toward the road), 'wall' bracket lantern on a facade (lamp at 3.8 m). Night preset puts the light + glow on each.
LAMP_Z = {'square': 3.9, 'avenue': 7.0, 'wall': 3.8}


def lamp_spots():
    out = []
    for x in (4.0, 16.0, 28.0, 40.0, 52.0):                       # square, south edge (in front of the arcade)
        out.append(('square', x, -17.8, 90.0))
    for x in (4.0, 16.0, 24.0, 38.0, 50.0, 60.0):                 # north edge, Lime Walk flanked by 24 / 38
        out.append(('square', x, 41.8, -90.0))
    out += [('square', 61.8, -12.0, 180.0), ('square', 61.8, 36.0, 180.0)]   # east edge
    out += [('square', 56.0, 8.0, 0.0), ('square', 57.5, 24.0, 0.0), ('square', 51.0, 28.5, 0.0)]   # m6 stop pools
    out += [('square', -2.4, -6.5, 0.0), ('square', -2.4, 34.5, 0.0)]       # town-hall steps ends
    out += [('square', 42.0, 18.0, 0.0)]                                     # behind the memorial (east side)
    x = 78.0
    while x < 188.0:                                             # avenue poles between the trees, both sides
        if not (140.0 < x < 160.0):
            out.append(('avenue', x, 3.4, 90.0))
        nx = 112.0 if x + 6.0 == 108.0 else x + 6.0          # 108 sat 0.4 m off the T0 -> Mill Street sight line
        if not (128.0 < nx < 160.0):
            out.append(('avenue', nx, 24.6, -90.0))
        x += 24.0
    for y in (52.0, 72.0, 92.0, 112.0):                           # Lime Walk
        out.append(('square', 25.2, y, 0.0))
    for y in (40.0, 60.0, 80.0, 100.0, 120.0):                    # Mill Street
        out.append(('avenue', 144.6 if y % 40 else 155.4, y, 0.0 if y % 40 else 180.0))
    for x in (-60.0, -45.0, -30.0, -16.0):                         # Bell Lane + Council Lane (wall brackets)
        out.append(('wall', x, -19.4, 90.0)); out.append(('wall', x, 43.4, -90.0))
    for y in (-10.0, 2.0, 38.0):                                   # station forecourt
        out.append(('avenue', 224.0, y, 180.0))
    out += [('avenue', 196.0, -12.0, 0.0), ('avenue', 196.0, 40.0, 0.0)]
    return out
