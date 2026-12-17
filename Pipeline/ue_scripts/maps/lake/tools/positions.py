# W14 LAKE: phase-2 position table (world m, L0 frame: +X across the lake, +Y right; bearing = deg from +X towards +Y).
import math, os, sys
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, HERE)
import layout as Lo
import structs as St
P = [("L0 post (belvedere terrace, eye +1.65)", 0, 0, 16.0),
     ("Stage (act23_stage spawnable space, bastion)", *Lo.STAGE, None),
     ("Fountain (park axis)", Lo.FOUNTAIN[0], Lo.FOUNTAIN[1], None),
     ("Police launch (moored, promenade)", Lo.POLICE_LAUNCH[0], Lo.POLICE_LAUNCH[1], Lo.WATER_Z),
     ("SUV 1 (motorcade, south drive)", *Lo.SUVS[0], None), ("SUV 2", *Lo.SUVS[1], None),
     ("Boathouse centre (floor deck)", Lo.BOATHOUSE[0], Lo.BOATHOUSE[1], Lo.BOATHOUSE_FLOOR_Z),
     ("Boathouse shore door (north wall)", *Lo.BOATHOUSE_SHORE_DOOR, Lo.BOATHOUSE_FLOOR_Z),
     ("Boathouse roof (ridge, upper storey top)", Lo.BOATHOUSE[0], Lo.BOATHOUSE[1], None),
     ("Team car (estate, apron)", Lo.TEAM_CAR[0], Lo.TEAM_CAR[1], None),
     ("Coach 1 / 2 / 3 (lay-by)", 169.0, -135.8, None),
     ("Photographer (beach, pier root)", *Lo.PHOTOGRAPHER, None),
     ("Pier root / head", 338, 72, None), ("Pier head", 313, 72, -3.45),
     ("Kiosk (yellow)", Lo.KIOSK[0], Lo.KIOSK[1], None),
     ("Cabins (row, x 356.5)", 356.5, 52.5, None),
     ("Campsite (caravans, tents)", *Lo.CAMPSITE, None),
     ("White villa", Lo.VILLA[0], Lo.VILLA[1], None),
     ("Groundskeeper (meadow)", *Lo.GROUNDSKEEPER, None),
     ("Tool shed", Lo.TOOL_SHED[0], Lo.TOOL_SHED[1], None), ("Mower", Lo.MOWER[0], Lo.MOWER[1], None)]
P += [("Hay bale %d%s" % (i + 1, " (the third bale)" if i == 2 else ""), x, y, None) for i, (x, y) in enumerate(Lo.HAY_BALES)]
P += [("Rifleman (prone, forest edge)", *Lo.RIFLEMAN, None), ("Hunter's stand (hide floor ~+4.3)", *Lo.HUNTERS_STAND, None)]
print("%-46s %8s %8s %7s %7s %7s" % ("spot", "x", "y", "z", "dist", "bearing"))
for n, x, y, z in P:
    z = St.gz(x, y) if z is None else z
    print("%-46s %8.1f %8.1f %7.2f %7.0f %7.2f" % (n, x, y, z, math.hypot(x, y), math.degrees(math.atan2(y, x))))
