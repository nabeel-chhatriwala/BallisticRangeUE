# W14 ACADEMY: Map A "Ridgeline Training Centre" -- the single source of coordinates (pure python, no numpy / unreal).
# World frame = UE frame in METRES: +X downrange (all posts face +X), +Y to the right, +Z up. Post frames (research
# map_concepts.md section 4) are the world frame shifted by the post: world = post + local.
#   R0 (0, 0)        rifle firing shed point 6 (m3), also the Bench
#   P1 (-75, -370)   pistol bay 3 lane 4 (m1)
#   P5 (0, -220)     armoury entrance canopy (m5)
# Used by prep_terrain.py (numpy heights / splats / scatter) and by the UE builders (via data/placements.json).
import math

POSTS = {"R0": (0.0, 0.0), "P1": (-75.0, -370.0), "P5": (0.0, -220.0)}


def p1(x, y):
    return (POSTS["P1"][0] + x, POSTS["P1"][1] + y)


def p5(x, y):
    return (POSTS["P5"][0] + x, POSTS["P5"][1] + y)


def polar(d, b_deg, post=(0.0, 0.0)):
    b = math.radians(b_deg)
    return (post[0] + d * math.cos(b), post[1] + d * math.sin(b))


# ------------------------------------------------------------------------------------------------ landscapes
# near: EXACTLY Range_Main's near frame (the shared dig material M_BRTerrain_Landscape bakes its mask constants:
# NearP = (-2200, -12800, 25) cm, 1016 x 1016 quads) -> 0.25 m, x -22..232, y -128..126, 8 x 8 components of 127 quads
NEAR = dict(x0=-22.0, y0=-128.0, quad=0.25, comps=8, qps=127, sections=1, zloc_cm=0.0, zscale=8.0)   # +-20.48 m (dig reads scale from the transform)
# far: 2 m quads on the 2 m grid (far mask constants FarP = (-43600, -102400, 200) cm with farCenterCm (110000, 0)
# are reproduced by any landscape whose origin is a multiple of 2 m); 9 x 9 components of 127 quads = 2286 m, x -530..1756,
# y -1144..1142; component (col 2, row 4) = x -22..232, y -128..126 = the near landscape (all holes, the only hole-material comp)
FAR = dict(x0=-530.0, y0=-1144.0, quad=2.0, comps=9, qps=127, sections=1, zloc_cm=8000.0, zscale=64.0)   # 254 m comps: the hole component = the near rect exactly
FAR_CENTER_M = (1100.0, 0.0)          # profile terrain.farCenterM (same as terrain.json mask.farCenterCm)


def near_size():
    return NEAR["comps"] * NEAR["qps"] * NEAR["sections"] + 1      # 1017


def far_size():
    return FAR["comps"] * FAR["qps"] * FAR["sections"] + 1         # 1135


# ------------------------------------------------------------------------------------------------ rifle range (m3)
# UKD slope profile along x (research section 6): 0 at 350, +8 at 500, +18 at 700, +32 at 900, +45 at 1000, +90 at 1150
PROFILE = [(-700.0, 0.0), (350.0, 0.0), (500.0, 8.0), (700.0, 18.0), (900.0, 32.0), (1000.0, 45.0), (1150.0, 90.0),
           (1215.0, 96.0), (1300.0, 84.0), (1420.0, 92.0), (1560.0, 118.0), (1700.0, 128.0)]

SHED = dict(x0=-6.0, x1=0.5, y0=-16.5, y1=16.5, slab_top=0.10, roof_back=2.8, roof_front=2.4)
SHED_POINTS = [(-0.6, -15.0 + 3.0 * k) for k in range(11)]       # point k+1; point 6 = (.., 0) = R0
TOWER = dict(c=(-9.0, 21.0), size=4.0, cab_floor=6.0, roof=9.0, flagpole=12.0)
KD_Y = -15.0
KD_DIST = [100, 200, 300, 400, 500, 600, 700, 800]
KD_BOARD_DY = -1.6                    # board on its berm crest (x = d + KD_BERM dx), 1.6 m left of the plate line: a board 4 m
                                      # left at ground level was hidden behind the next-nearer berm (300) from R0
KD_BERM = dict(dx=5.0, h=2.5, crest_len=6.0, base_len=12.0, crest_dep=1.5, base_dep=8.0)
SAFETY_BERM = dict(y=-45.0, x0=0.0, x1=400.0, h=4.0, crest=2.0, slope=1.25)
BUNKER = dict(c=(350.0, 40.0), size=(4.0, 6.0, 2.5), yaw=0.0)     # 6 m long side faces the shooter

# m3 plates (research table, R0 frame = world); ground z comes from the terrain (data/placements.json)
UKD = {"U1": (454.4, 23.8), "U2": (538.3, 85.3), "U3": (664.9, 11.6), "U4": (783.2, 103.1), "U5": (922.7, 64.5)}
GLINT = {"g%d" % (i + 1): polar(d, b) for i, (d, b) in enumerate([(505, 2.0), (548, 5.5), (590, 0.5), (628, 4.0),
                                                                   (662, 1.5), (698, 5.0)])}
KD = {"kd%d" % d: (float(d), KD_Y) for d in KD_DIST}

# landmarks for Okafor's calls (each within ~10 m of its plate, BEHIND or beside it on the line of sight)
LANDMARKS = {
    "white_boulder": dict(c=(461.0, 25.6), note="U1 plate in front of it"),
    "lone_pine": dict(c=(547.0, 88.6), note="U2 plate under it (behind the plate on the line of sight)"),
    "car_hulk": dict(c=(667.5, 18.8), yaw=28.0, note="U3 plate left of it"),
    "fence_corner": dict(c=(786.5, 105.5), note="U4 plate at the corner post"),
    "stone_pen": dict(c=(935.0, 67.0), size=8.0, yaw=8.0, note="U5 plate below it"),
    "bunker": dict(c=(350.0, 40.0), note="concrete observation bunker"),
    "radio_mast": dict(c=(1150.0, 40.0), h=60.0, note="ridge skyline"),
}
FENCE_UKD = [(786.5, 45.0), (786.5, 105.5), (848.0, 105.5)]       # ~120 m, corner post at the middle point
FIREBREAK = [(492.0, 14.0), (540.0, 66.0), (705.0, 70.0), (712.0, 8.0), (580.0, -4.0)]   # mown terrace hull (g1..g6)

# wind flags: 6 m poles along y -30 at these ranges; light + heavy pair at 300 / 700; two on the UKD slope
FLAGS_KD = [10, 30, 100, 300, 500, 700, 900]
FLAGS_PAIR = [300, 700]
FLAGS_Y = -30.0
FLAGS_UKD = [(450.0, 60.0), (800.0, 110.0)]

# m3 firing wedge: no trees at bearings -6..+13 deg out to 1100 m (research -5..+12 + 1 deg margin)
WEDGE = (-6.0, 13.0, 1150.0)


def field_edges(x):
    """open (tree-free) rifle field: y_left, y_right at range x"""
    xx = max(0.0, x)
    return (-60.0 - 0.08 * xx, 75.0 + 0.26 * xx)


# ------------------------------------------------------------------------------------------------ pistol bays (m1)
BAY_Y = [-64.0, -32.0, 0.0, 32.0]          # P1 frame, bays 1..4 (bay 3 = the m1 bay at y 0)
LANE_Y = [-10.2 + 3.4 * k for k in range(7)]   # lanes 1..7, lane 4 = 0
BAY = dict(half=12.0, x_canopy0=-3.5, x_canopy1=1.0, roof=3.0, rail_x0=2.0, rail_x1=26.0, rail_h=0.3, rail_dy=-1.2,
           frame_x=25.0, frame_dy=-0.8, impact_toe=28.0, impact_crest=34.0, impact_top=36.0, impact_back=43.0, impact_h=6.0,
           side_h=3.5, side_crest=0.5, side_x0=-2.0, side_x1=30.0)
SIDE_BERMS_Y = [-80.0, -48.0, -16.0, 16.0, 48.0]
BAY_LINES = [3, 5, 7, 10, 15, 25]
BOOTH = dict(c=(-6.0, -9.0), size=3.0, wall=(-6.0, -7.4))          # bay 3 only: Mendel's wall on the +Y face
LOAD_TABLES = [(-8.0, -2.0), (-8.0, 2.0), (-8.0, 6.0), (-8.0, 10.0)]
AMMO_BUNKER = dict(c=(-11.0, -3.5), size=2.0)
PISTOL_ROAD_X = -14.0                      # P1 frame gravel service road


# ------------------------------------------------------------------------------------------------ campus + pad (m5)
# P5 frame values from research table (kept), converted with p5()
ARMOURY = dict(origin=(-2.0, -236.5), yaw=90.0, bays=10, door_bay=5)   # kit "armoury": 30 x 14 m, facade at x -2 facing +X
CANOPY = dict(x0=-2.0, x1=2.0, y0=-223.0, y1=-217.0, h=3.2)
LOCKER = p5(-9.5, 1.0)
CASE_TABLE = p5(-3.0, 1.7)
PAD = dict(x0=20.0, x1=226.0, y0=-230.0, y1=-140.0)
SKID = dict(c=p5(150.0, 40.0), r=20.0)
COVER_CARS = [p5(161.0, 43.0), p5(173.0, 49.0), p5(190.0, 56.0)]     # long side to the post; the middle one red
CARPARK_BERM = dict(x0=47.0, x1=53.0, crest0=49.4, crest1=50.6, y_n=-232.0, y_s=-266.0, h=1.8)
CARPARK = dict(x0=52.0, x1=90.0, y0=-265.0, y1=-234.0)
CARPARK_CARS = [(76.4, -240.0, 90.0), (79.0, -240.0, 90.0), (84.2, -240.5, 92.0),
                (58.5, -259.5, 270.0), (71.5, -259.5, 268.0), (81.9, -259.0, 270.0)]
HOLLIS_CAR = p5(66.5, -24.0)
HUT = dict(c=p5(100.0, -18.0), size=(4.0, 3.0))
FUEL = dict(c=p5(100.0, 48.0), size=(8.0, 6.0))
CARPORT = dict(x0=62.0, x1=82.0, y0=-190.0, y1=-182.0)
CARPORT_VANS = [(66.5, -186.0, 0.0), (77.0, -186.0, 0.0)]
FLOODLIGHTS = [p5(110.0, -12.0), p5(110.0, 86.0), p5(200.0, -12.0), p5(200.0, 86.0)]
PAD_FENCE_X = 226.0
GATE = dict(c=p5(226.0, 60.0), y0=-177.0, y1=-151.0)               # open vehicle gate (covers the wave-1 routes)
VILLAGE = dict(street_y0=-300.0, street_y1=-290.0, x0=58.0, x1=164.0, bays=4, bay_w=3.2,
               xs=[60.0, 86.0, 112.0, 138.0])       # 8 kit "shell" facades: north row front at y -290 (faces -Y), south row front at y -300
# other campus buildings (kit types; origin = front-left corner, yaw per kit convention: front faces local -y)
CAMPUS = [
    dict(type="precast_3", label="AdminBlock", origin=(-130.0, -238.0), yaw=0.0, note="admin block 39 x 12, front on the main road (-Y)"),
    dict(type="precast_3", label="Dormitory", origin=(-130.0, -205.0), yaw=0.0, note="dormitory 39 x 12"),
    dict(type="precast_2", label="RangeOffice", origin=(-80.0, -238.0), yaw=0.0, note="range office + classroom 30 x 12"),
    dict(type="garage", label="MotorPool", origin=(-50.0, -262.0), yaw=180.0, note="motor-pool garage 18 x 10, doors face +Y (main road)"),
    dict(type="gatehouse", label="Gatehouse", origin=(-194.0, -274.0), yaw=90.0, note="gatehouse 6 x 4 at the west gate, faces +X"),
]
WATER_TOWER = dict(c=(-62.0, -172.0), h=25.0)
GATE_WEST = dict(x=-200.0, road_y=-262.0, barrier=(-191.0, -262.0))
FLAGPOLES = [(-186.0, -248.0), (-186.0, -244.5), (-186.0, -241.0)]

# roads (centreline polylines, width m, surface: asphalt | gravel)
ROADS = [
    dict(name="main", w=7.0, surf="asphalt", pts=[(-540.0, -269.0), (-420.0, -266.0), (-260.0, -262.0), (-150.0, -258.0), (-90.0, -254.0), (-40.0, -248.0)]),
    dict(name="campus_loop", w=6.0, surf="asphalt", pts=[(-40.0, -248.0), (-24.0, -244.5), (12.0, -244.5), (22.0, -236.0)]),
    dict(name="campus_north", w=6.0, surf="asphalt", pts=[(-146.0, -258.0), (-146.0, -150.0), (-25.0, -150.0)]),
    dict(name="range_road", w=5.0, surf="gravel", pts=[(-25.0, -150.0), (-24.0, -95.0), (-27.0, -55.0), (-22.0, -26.0)]),
    dict(name="range_park", w=12.0, surf="gravel", pts=[(-22.0, -26.0), (-19.0, -10.0)]),
    dict(name="pistol_road", w=5.0, surf="gravel", pts=[(-89.0, -254.0), p1(PISTOL_ROAD_X, 60.0), p1(PISTOL_ROAD_X, -86.0)]),
    dict(name="village_street", w=10.0, surf="asphalt", pts=[(40.0, -295.0), (170.0, -295.0)]),
    dict(name="village_link", w=6.0, surf="asphalt", pts=[(40.0, -295.0), (33.0, -268.0), (22.0, -246.0)]),
    dict(name="ukd_track", w=3.5, surf="gravel", pts=[(-14.0, 26.0), (60.0, 33.0), (200.0, 35.0), (330.0, 31.0), (346.0, 36.0)]),
]

# perimeter fence (chain link) polyline, with gaps (gate openings) given as (x0, y0, x1, y1) boxes
PERIMETER = [(-200.0, -120.0), (226.0, -120.0), (226.0, -330.0), (0.0, -330.0), (0.0, -485.0), (-200.0, -485.0), (-200.0, -120.0)]
FENCE_GAPS = [(-210.0, -262.0, -190.0, -247.0),   # west gate (barrier)
              (220.0, -177.0, 232.0, -151.0),     # pad vehicle gate (open)
              (-34.0, -126.0, -14.0, -114.0)]     # range road gate (open)

# flat build platforms: (x0, y0, x1, y1, z, falloff m)
PLATFORMS = [
    (-150.0, -335.0, 240.0, -112.0, 0.0, 45.0),     # campus + pad + village
    (-112.0, -492.0, -18.0, -300.0, 0.0, 40.0),     # pistol bays
    (-48.0, -40.0, 30.0, 40.0, 0.0, 25.0),          # rifle shed + tower + car park (flat)
]

# corridors kept clear of props / kerbs (m5 scripted moves, world coordinates) -- checked by prep_terrain.py
CORRIDORS = {
    "carrier": [p5(62, -20), p5(45, 0), p5(30, 2.5), p5(8, 2.5), p5(5, 2)],
    "flanker": [p5(60, -24), p5(45, -2)],
    "staff1": [p5(100, -12), p5(100, 42)],
    "staff2": [p5(98, -13.5), p5(97, 41)],
    "hollis": [p5(68.5, 33), p5(64.8, -21.5)],
    "w1a": [p5(240, 60), p5(178, 50)],
    "w1b": [p5(252, 70), p5(195, 57)],
    "w1c": [p5(230, 47), p5(166, 44)],
}
