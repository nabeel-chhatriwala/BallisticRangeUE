# W14 LAKE: Map C "Elstrand Lake" -- the single source of truth for positions (world metres, post L0 = origin).
# Pure data + tiny geometry helpers; imported by prep_lake.py (numpy, WSL) and the UE build scripts (ue-py, Windows).
# Frame (contract): +X = into the sector (east, across the lake), +Y = right (north), z up. Hotel ground z 0.
# Research: wave14/research/map_concepts.md section 4 "m4 Lakeside" + section 6 "Map C". Far-shore coordinates KEPT;
# the stage group is on the hotel axis (y 0); see STATUS.md "Layout" for every deviation from the research.
import math

POST = (0.0, 0.0, 16.0)          # BRPost_L0: belvedere roof terrace (hotel ground z 0)
WATER_Z = -4.5                   # lake level
PROM_Z = -3.0                    # promenade / quay top
LAKE_BOX = (106.0, 340.0, -130.0, 90.0)   # x0, x1, y0, y1 (BRWater box; the landscape shapes the water)

# ---------------------------------------------------------------- water edge (polygon at the waterline, CCW not required)
LAKE = [(108, -90), (108, -12), (113, -12), (115.6, -9.4), (116.8, -5), (117, 0), (116.8, 5), (115.6, 9.4), (113, 12),
        (108, 12), (108, 20), (114, 28), (122, 34), (130, 38), (142, 41.5), (157, 44.2), (169, 45), (181, 46.5),
        (195, 48), (220, 50), (245, 52.5), (272, 55), (300, 58), (309, 66), (315, 76), (326, 84), (333, 79), (336, 66),
        (337, 50), (335, 20), (331, -20), (323, -60), (311, -100), (292, -110), (270, -117), (245, -122), (220, -125),
        (196, -123), (175, -120), (150, -116), (130, -110), (118, -102), (111, -96)]

# quay walls (vertical granite walls along the promenade; polyline segments with the land on the left of travel)
QUAY = [
    [(111, -96), (108, -90), (108, -12), (113, -12), (115.6, -9.4), (116.8, -5), (117, 0), (116.8, 5), (115.6, 9.4),
     (113, 12), (108, 12), (108, 20), (114, 28), (122, 34), (130, 38)],
    [(130, -110), (118, -102), (111, -96)],
]
QUAY_TOP = PROM_Z + 0.15         # coping stone top (15 cm kerb above the paving)
QUAY_FOOT = -7.6                 # wall foot (below the bed at the wall)
QUAY_BED = -6.6                  # lake bed at the wall face

# ---------------------------------------------------------------- hard surfaces (landscape "flats")
PROMENADE = (92.0, 108.0, -96.0, 20.0)         # x0, x1, y0, y1 at PROM_Z (paved)
BASTION = (108.0, 117.0, -12.0, 12.0)          # stage terrace in front of the hotel axis (paved, PROM_Z)
HOTEL_PLATEAU = (-46.0, 4.0, -66.0, 66.0)      # hotel + forecourt + car park, z 0
HOTEL_TERRACE = (2.0, 13.0, -38.0, 38.0)       # gravel terrace on the lake side of the hotel, z 0
PARK = (2.0, 92.0, -62.0, 62.0)                # lawn slope z 0 (x 2) -> PROM_Z (x 92)
CAR_PARK = (-44.0, -26.0, -60.0, -20.0)        # behind the hotel (south-west), asphalt (oil stains in the shader)
FOUNTAIN = (34.0, 0.0, 6.5)                    # centre x, y, basin radius
AXIS_WALK = 3.0                                # half width of the gravel axis walk (hotel terrace -> fountain -> promenade)
PARK_PATHS = [  # gravel paths (polyline, half width)
    ([(13, 0), (27.5, 0)], AXIS_WALK), ([(40.5, 0), (92, 0)], AXIS_WALK),
    ([(13, -30), (92, -30)], 1.6), ([(13, 30), (92, 30)], 1.6),                       # side walks under the lime rows
    ([(34, -6.5), (34, -30)], 1.3), ([(34, 6.5), (34, 30)], 1.3),                    # cross walk through the fountain
]
# roads (asphalt), polyline + half width; z follows the terrain (smoothed)
SOUTH_DRIVE = [(-30, -52), (0, -52), (40, -54), (80, -56), (98, -57)]
SHORE_ROAD = [(98, -57), (101, -75), (108, -104), (120, -118), (140, -127.5), (170, -131), (200, -132), (230, -134),
              (262, -129), (292, -120), (318, -108), (345, -94), (362, -72), (374, -52), (380, -36)]
ROAD_HW = 3.2
LAYBY = [(140, -135.8), (205, -135.8)]         # coach lay-by on the south side of the road (screen of the left sector)
LAYBY_HW = 2.4
NORTH_PATH = [(108, 20), (114, 28), (122, 34), (130, 38), (142, 44), (157, 49.5), (181, 51), (196, 54), (220, 57.5),
              (250, 60.5), (280, 63.5), (300, 68), (312, 84), (326, 92), (340, 97)]          # lakeside gravel path to the lido
NORTH_PATH_HW = 1.8
FARM_TRACK = [(380, -36), (386, 0), (392, 40), (400, 78), (412, 98), (440, 118), (470, 132), (492, 142)]   # villa -> shed -> meadow
FARM_TRACK_HW = 1.6

# ---------------------------------------------------------------- far shore
BEACH = [(337, -20), (352, -20), (356, 30), (360, 70), (352, 100), (330, 98), (318, 88), (326, 84), (333, 79), (336, 66), (337, 50), (335, 20)]
FOREST_EDGE = [(470, -60), (476, 40), (480, 120), (509.6, 154.5), (600, 260), (640, 330)]   # (480,120)->(600,260) research
RIFLEMAN = (512.0, 152.5)        # prone, in the grass at the forest edge (gen_m4 SHOOTER, kept)
RIFLEMAN_Z = 12.0                # ground z at the rifleman (research: "z about +12")
HUNTERS_STAND = (522.0, 158.0)   # raised hide, cabin 2 x 2 m on 4 m legs
PHOTOGRAPHER = (345.0, 75.0)     # beach, root of the lido pier
GROUNDSKEEPER = (410.0, 100.0)
TOOL_SHED = (414.0, 104.5, 15.0)  # x, y, yaw (gen_m4)
MOWER = (406.5, 103.0, 200.0)
PIER = ((338.0, 72.0), (313.0, 72.0), 3.0)   # root, head, width (25 x 3 m)
KIOSK = (352.0, 92.0, 12.0, 6.0, 0.0)        # centre, size x/y, yaw ("the yellow kiosk")
CABINS = [(356.5, 45.0 + 3.0 * i) for i in range(6)]   # 6 changing cabins 2 x 2 x 2.5 m, y 45..60
VILLA = (397.0, -44.0, 12.8, 12.0)           # white villa, red hip roof: centre, width (along y, facade faces -X), depth
#   (moved east of the shore road end at (380, -36); the research point (380, -40) sits on the road)
CAMPSITE = (360.0, -90.0)
CARAVANS = [(366, -82, 70), (360, -97, 100), (375, -88, 40), (365, -106, 120)]   # x, y, yaw (land side of the shore road)
TENTS = [(356, -110, 20), (380, -100, 75)]
HAY_BALES = [(436, 118), (452, 131), (468, 139), (484, 149), (497, 158)]   # "the third bale" = (468, 139)

# ---------------------------------------------------------------- near shore
STAGE = (110.5, 0.0)             # act23_stage 3 x 8 m (mission spawnable; this space stays free)
PRESS_RISER = (90.0, -16.0)
SUVS = [(96.0, -56.0), (86.0, -58.0)]       # motorcade (KIT vehicles) on the south drive, facing -X? (evac goal)
BOATHOUSE = (169.0, 42.0, 24.0, 10.0)       # centre, size (x along the shore, y), 2 storeys, timber on piles
BOATHOUSE_SHORE_DOOR = (174.5, 47.0)        # north wall door (team1/team2 step out here)
TEAM_CAR = (181.0, 50.5, 15.0)
BOATHOUSE_FLOOR_Z = -3.0                    # floor deck top = the apron / path level (shore door flush, AI corridor)
BOATHOUSE_APRON = (155.0, 195.0, 47.0, 58.0)  # flat hard-standing north of the boathouse at BOATHOUSE_FLOOR_Z
# flat building pads (cx, cy, sx, sy, yaw, z or None = ground at the centre, feather m)
PADS = [(352.0, 92.0, 14.0, 8.0, 0.0, None, 3.0), (356.5, 52.5, 4.0, 20.0, 0.0, None, 2.5),
        (414.0, 104.5, 6.0, 5.0, 15.0, None, 2.5), (397.0, -44.0, 16.0, 18.0, 0.0, None, 6.0)]
COACHES = [(152.0, -135.8, 0.0), (169.0, -135.8, 0.0), (186.0, -135.8, 0.0)]   # x, y, yaw on the lay-by
DINGHIES = [(232, -44, 30), (240, -52, 80), (251, -47, 140), (259, -58, 200)]    # moored, pennants (wind cue)
ROWING_BOATS = [(160, 34.5, 92), (164, 34.0, 88), (168, 34.6, 95), (176.5, 34.2, 90), (148, 40.5, 15), (190, 44.0, -10)]
POLICE_LAUNCH = (126.0, -20.0, 95.0)
EXTRAS_LAWN = (55.0, 92.0, -30.0, 30.0)     # 30-40 non-interactive extras (mission side)

# ---------------------------------------------------------------- sightline rules
SECTOR_BEARINGS = (8.0, 20.0)    # no trees at bearings +8..+20 between x 110 and 500
SECTOR_X = (110.0, 500.0)
LIME_ROWS = [(x, side * 37.0) for side in (-1, 1) for x in range(20, 100, 8)]   # 2 x 10 clipped limes


def bearing(x, y):
    return math.degrees(math.atan2(y, x))


def in_sector(x, y, margin=1.0):
    b = bearing(x, y)
    return SECTOR_X[0] - 5 <= x <= SECTOR_X[1] and SECTOR_BEARINGS[0] - margin <= b <= SECTOR_BEARINGS[1] + margin


def point_in_poly(x, y, poly):
    inside = False
    n = len(poly)
    j = n - 1
    for i in range(n):
        xi, yi = poly[i]; xj, yj = poly[j]
        if (yi > y) != (yj > y) and x < (xj - xi) * (y - yi) / (yj - yi + 1e-12) + xi:
            inside = not inside
        j = i
    return inside


def polyline_dist(x, y, pts):
    best = 1e9
    for (ax, ay), (bx, by) in zip(pts[:-1], pts[1:]):
        dx, dy = bx - ax, by - ay
        t = max(0.0, min(1.0, ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy)))
        best = min(best, math.hypot(x - ax - t * dx, y - ay - t * dy))
    return best


# landscapes (world metres): near 0.25 m (dig RT 1016 quads = 254 m, terrain.json tile config tuned for it), far 1 m
NEAR = {"origin": (-30.0, -127.0), "quad": 0.25, "size": 1017, "sections": 1, "quads": 127, "zscale_cm": 8.0}
FAR = {"origin": (-330.0, -620.0), "quad": 1.0, "size": 1639, "sections": 2, "quads": 63, "zscale_cm": 128.0}
FAR_DROP = 4.0                   # the far landscape sinks this far under the near landscape's rect (no hole material)
FAR_CENTER = (450.0, 150.0)      # profile terrain.farCenterM: centre of the far dig mask (1536 x 1024 m at 1 m)
MASK_NEAR = (1016, 1016)
MASK_FAR = (1536, 1024)
# splat frames (world x0, y0, size x, size y in metres; the shader samples in the godot frame (Y, -X))
SPLAT_NEAR = (-30.0, -127.0, 256.0, 256.0)      # 2048 px (12.5 cm)
SPLAT_MID = (-330.0, -620.0, 2048.0, 2048.0)    # 2048 px (1 m)
SPLAT_FAR = (-1354.0, -1644.0, 4096.0, 4096.0)  # 512 px (8 m)
