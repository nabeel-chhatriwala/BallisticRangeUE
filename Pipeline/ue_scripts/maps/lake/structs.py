# W14 LAKE: architecture + placement spec (offline, numpy).  ~/ai-video/venv/bin/python -I structs.py
# -> out/structs.json:
#   "meshes": {name: {"kind": "box"|"cyl"|"wall", ...}}   built by blender/lake_arch.py (one GLB each, world-scale UVs)
#   "actors": [{"mesh", "mat", "loc" [m], "rot" [roll, pitch, yaw], "label", "folder", "level", "tags", "coll"}]
#   "kit":    [{"spec": {...}, "folder", "level"}]          kit.place_building
#   "kit_props": [{"name", "loc", "yaw", "folder", "level"}]  kit.place_prop
#   "gen":    [{"mesh": "SM_Lake_<x>", "loc", "rot", ...}]   meshes from blender/gen_props.py (W14 LAKE helper)
# Frames: box / wall meshes span x 0..L, y -t/2..t/2, z 0..H (put() takes the min corner); cylinders: bottom centre.
# A building is placed in a local frame (origin, yaw): world = origin + Rz(yaw) * local.
import json, math, os, sys
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import layout as Lo

DATA = os.path.join(HERE, "data")
OUT = os.path.join(HERE, "out")
os.makedirs(OUT, exist_ok=True)
META = json.load(open(os.path.join(DATA, "meta.json")))
HN = np.load(os.path.join(DATA, "hn.npy")); HF = np.load(os.path.join(DATA, "hf.npy"))
NO = Lo.NEAR["origin"]; NQ = Lo.NEAR["quad"]; NN = Lo.NEAR["size"]
FO = Lo.FAR["origin"]; FN = Lo.FAR["size"]


def _bil(H, fx, fy):
    ix = int(math.floor(fx)); iy = int(math.floor(fy)); tx = fx - ix; ty = fy - iy
    ix = min(max(ix, 0), H.shape[1] - 2); iy = min(max(iy, 0), H.shape[0] - 2)
    return float(H[iy, ix] * (1 - tx) * (1 - ty) + H[iy, ix + 1] * tx * (1 - ty) + H[iy + 1, ix] * (1 - tx) * ty + H[iy + 1, ix + 1] * tx * ty)


def gz(x, y):
    """ground height (m) as the landscapes render it (near where it covers, else far)"""
    fx = (x - NO[0]) / NQ; fy = (y - NO[1]) / NQ
    if 0 <= fx <= NN - 1 and 0 <= fy <= NN - 1:
        return _bil(HN, fx, fy)
    return _bil(HF, x - FO[0], y - FO[1])


def r2(v):
    return round(v + 0.0, 3)


def key(v):
    return ("%.2f" % v).replace(".", "p").replace("-", "m")


MESHES = {}
ACTORS = []
KIT = []
KIT_PROPS = []
GEN = []


def box_mesh(sx, sy, sz):
    n = "SM_LakeA_Box_%sx%sx%s" % (key(sx), key(sy), key(sz))
    MESHES[n] = {"kind": "box", "size": [r2(sx), r2(sy), r2(sz)]}
    return n


def cyl_mesh(r, h):
    n = "SM_LakeA_Cyl_r%s_h%s" % (key(r), key(h))
    MESHES[n] = {"kind": "cyl", "r": r2(r), "h": r2(h), "seg": 12}
    return n


def wall_mesh(L, H, t, holes, tag):
    """wall panel L (x) x t (y) x H (z) minus through-openings holes [(x0, z0, x1, z1)]"""
    n = "SM_LakeA_Wall_%s_%sx%sx%s" % (tag, key(L), key(H), key(t))
    MESHES[n] = {"kind": "wall", "size": [r2(L), r2(t), r2(H)], "holes": [[r2(a) for a in h] for h in holes]}
    return n


class Frame:
    def __init__(self, ox, oy, oz, yaw):
        self.o = (ox, oy, oz); self.yaw = yaw
        self.c = math.cos(math.radians(yaw)); self.s = math.sin(math.radians(yaw))

    def w(self, lx, ly, lz=0.0):
        return (self.o[0] + lx * self.c - ly * self.s, self.o[1] + lx * self.s + ly * self.c, self.o[2] + lz)


def put(mesh, mat, loc, yaw, label, folder, level="Structures", pitch=0.0, roll=0.0, tags=(), coll="auto"):
    # box / wall meshes are built centred on their local y (a mirrored-Y import cannot shift them); loc is the min corner
    m = MESHES[mesh]
    if m["kind"] in ("box", "wall"):
        h = m["size"][1] / 2.0
        loc = (loc[0] - h * math.sin(math.radians(yaw)), loc[1] + h * math.cos(math.radians(yaw)), loc[2])
    ACTORS.append({"mesh": mesh, "mat": mat, "loc": [r2(loc[0]), r2(loc[1]), r2(loc[2])], "rot": [r2(roll), r2(pitch), r2(yaw)],
                   "label": label, "folder": folder, "level": level, "tags": list(tags), "coll": coll})


def fbox(F, lx, ly, lz, sx, sy, sz, mat, label, folder, yaw_off=0.0, **kw):
    """box in frame F, min corner at local (lx, ly, lz), extents along the frame axes (yaw_off 90: x along local +Y)"""
    put(box_mesh(sx, sy, sz), mat, F.w(lx, ly, lz), F.yaw + yaw_off, label, folder, **kw)


def fwall(F, lx, ly, lz, L, H, t, holes, tag, mat, label, folder, yaw_off=0.0, **kw):
    put(wall_mesh(L, H, t, holes, tag), mat, F.w(lx, ly, lz), F.yaw + yaw_off, label, folder,
        coll="complex" if holes else "auto", **kw)


def fcyl(F, lx, ly, lz, r, h, mat, label, folder, **kw):
    put(cyl_mesh(r, h), mat, F.w(lx, ly, lz), F.yaw, label, folder, **kw)


# materials (MI names; build_lake_mats.py). Names carry classify.json keywords (timber/plank -> pine, stone, glass, steel ...)
M_RED = "MI_Lake_Timber_Siding_Red"; M_YEL = "MI_Lake_Timber_Siding_Yellow"; M_WHT = "MI_Lake_Timber_Siding_White"
M_BLU = "MI_Lake_Timber_Siding_Blue"; M_DECK = "MI_Lake_Timber_Plank_Deck"; M_PILE = "MI_Lake_Timber_Rough_Pile"
M_RAW = "MI_Lake_Timber_Raw_Board"; M_TRIM = "MI_Lake_Timber_Frame_White"; M_CORR = "MI_Lake_Steel_Corrugated_Roof"
M_QUAY = "MI_Lake_Stone_Quay_Sandstone"; M_COPE = "MI_Lake_Stone_Coping"; M_GLASS = "MI_Lake_Glass_Window"
M_CONC = "MI_Lake_Concrete_Footing"; M_FELT = "MI_Lake_Timber_Roof_Board"; M_DARK = "MI_Lake_Timber_Interior_Dark"

# =========================================================================================== quay wall + coping
def quay():
    t, cw, ch = 0.9, 1.05, 0.25
    top = Lo.QUAY_TOP; wall_top = top - ch; foot = Lo.QUAY_FOOT
    n = 0
    for pl in Lo.QUAY:
        # land must be on the left of travel; check with the lake polygon
        a, b = pl[0], pl[1]
        mx, my = (a[0] + b[0]) / 2, (a[1] + b[1]) / 2
        dx, dy = b[0] - a[0], b[1] - a[1]; L = math.hypot(dx, dy)
        lx, ly = mx - dy / L * 1.5, my + dx / L * 1.5
        if Lo.point_in_poly(lx, ly, Lo.LAKE):
            pl = list(reversed(pl))
        for i in range(len(pl) - 1):
            a, b = pl[i], pl[i + 1]
            dx, dy = b[0] - a[0], b[1] - a[1]; L = math.hypot(dx, dy)
            yaw = math.degrees(math.atan2(dy, dx))
            k = max(1, int(math.ceil(L / 6.0)))
            for j in range(k):
                l0 = L * j / k; ln = L / k
                F = Frame(a[0] + dx / L * l0, a[1] + dy / L * l0, 0.0, yaw)
                fbox(F, 0.0, 0.0, foot, ln, t, wall_top - foot, M_QUAY, "Quay_Wall_%03d" % n, "Promenade/Quay")
                fbox(F, 0.0, -0.12, wall_top, ln, cw, ch, M_COPE, "Quay_Coping_%03d" % n, "Promenade/Quay")
                n += 1
            # corner block at the joint (covers the mitre gap)
            if i < len(pl) - 2:
                c_ = pl[i + 1]; yaw2 = math.degrees(math.atan2(pl[i + 2][1] - c_[1], pl[i + 2][0] - c_[0]))
                turn = (yaw2 - yaw + 540) % 360 - 180
                if abs(turn) > 3.0:
                    bis = yaw + turn / 2
                    F = Frame(c_[0], c_[1], 0.0, bis)
                    fbox(F, -0.5, -0.12, foot, 1.0, t + 0.12, wall_top - foot, M_QUAY, "Quay_Corner_%03d" % n, "Promenade/Quay")
                    fbox(F, -0.55, -0.12, wall_top, 1.1, cw, ch, M_COPE, "Quay_CornerCoping_%03d" % n, "Promenade/Quay")
    return n


# =========================================================================================== pier (lido)
def pier():
    (rx, ry), (hx, hy), w = Lo.PIER
    top = -3.45; deck_t = 0.1; beam_h = 0.25
    L = math.hypot(hx - rx, hy - ry) + 3.0          # 3 m extra onto the beach (abutment)
    yaw = math.degrees(math.atan2(hy - ry, hx - rx))
    # frame: origin at the beach end (3 m inland of the root), x toward the head, y across (-w/2 .. w/2)
    ux, uy = (hx - rx) / (L - 3.0), (hy - ry) / (L - 3.0)
    F = Frame(rx - ux * 3.0, ry - uy * 3.0, 0.0, yaw)
    nsec = int(round(L / 4.0)); sl = L / nsec
    for i in range(nsec):
        fbox(F, i * sl, -w / 2, top - deck_t, sl, w, deck_t, M_DECK, "Pier_Deck_%02d" % i, "Lido/Pier")
    for s_ in (-w / 2 + 0.25, w / 2 - 0.45):
        for i in range(nsec):
            fbox(F, i * sl, s_, top - deck_t - beam_h, sl, 0.2, beam_h, M_PILE, "Pier_Stringer_%s_%02d" % ("L" if s_ < 0 else "R", i), "Lido/Pier")
    nb = int(round(L / 2.5)); bl = L / nb
    k = 0
    for i in range(nb + 1):
        lx = min(i * bl, L - 0.25)
        fbox(F, lx - 0.12 if i else 0.0, -w / 2 - 0.1, top - deck_t - beam_h - 0.25, 0.25, w + 0.2, 0.25, M_PILE, "Pier_Headstock_%02d" % i, "Lido/Pier")
        for s_ in (-w / 2 + 0.15, w / 2 - 0.15):
            wx, wy, _ = F.w(lx if i else 0.15, s_)
            g = gz(wx, wy)
            ptop = top - deck_t - beam_h - 0.25
            if ptop - g < 0.15:
                continue
            h = ptop - (g - 1.2)
            fcyl(Frame(wx, wy, 0.0, yaw), 0, 0, g - 1.2, 0.13, h, M_PILE, "Pier_Pile_%02d" % k, "Lido/Pier"); k += 1
    # abutment: a timber crib under the beach end down to the sand
    wx, wy, _ = F.w(0.0, 0.0)
    g = gz(*F.w(1.5, 0.0)[:2])
    if top - deck_t - beam_h - g > 0.1:
        fbox(F, 0.0, -w / 2, g - 0.3, 1.5, w, top - deck_t - beam_h - g + 0.3, M_PILE, "Pier_Abutment", "Lido/Pier")
    # mooring posts at the head
    for s_ in (-w / 2 - 0.2, w / 2 + 0.2):
        wx, wy, _ = F.w(L - 0.4, s_)
        g = gz(wx, wy)
        fcyl(Frame(wx, wy, 0.0, yaw), 0, 0, g - 1.0, 0.14, top + 0.7 - g + 1.0, M_PILE, "Pier_Bollard_%s" % ("L" if s_ < 0 else "R"), "Lido/Pier")
    return L


# =========================================================================================== boathouse
def boathouse():
    cx, cy, BL, BW = Lo.BOATHOUSE
    fz = Lo.BOATHOUSE_FLOOR_Z
    F = Frame(cx - BL / 2, cy - BW / 2, 0.0, 0.0)        # local x 0..24 along the shore, y 0 (lake side) .. 10 (shore side)
    fo = "Boathouse"
    t = 0.15
    # piles + bearers + floor
    k = 0
    for px in (0.3, 4.0, 8.0, 12.0, 16.0, 20.0, 23.7):
        for py in (0.3, 5.0, 9.7):
            wx, wy, _ = F.w(px, py)
            g = gz(wx, wy)
            ptop = fz - 0.3 - 0.3
            if ptop - g < 0.1:
                fbox(F, px - 0.25, py - 0.25, g - 0.3, 0.5, 0.5, ptop - g + 0.3, M_CONC, "BH_Footing_%02d" % k, fo + "/Piles"); k += 1
                continue
            fcyl(F, px, py, g - 1.5, 0.16, ptop - g + 1.5, M_PILE, "BH_Pile_%02d" % k, fo + "/Piles"); k += 1
    for i, py in enumerate((0.15, 4.85, 9.55)):
        fbox(F, 0.0, py, fz - 0.6, BL, 0.3, 0.3, M_PILE, "BH_Bearer_%d" % i, fo + "/Piles")
    for i in range(3):
        fbox(F, 8.0 * i, 0.0, fz - 0.3, 8.0, BW, 0.3, M_DECK, "BH_Floor_%d" % i, fo + "/Floor")
    g_h, u_h, slab = 3.2, 2.8, 0.25
    z1 = fz + g_h; z2 = z1 + slab; z3 = z2 + u_h
    # ground storey: south (lake) 3 boat doors, north shore door + windows, ends with a window
    for i in range(3):
        fwall(F, 8.0 * i, 0.0, fz, 8.0, g_h, t, [(2.3, 0.0, 5.7, 2.7)], "boatdoor", M_RED, "BH_G_South_%d" % i, fo + "/Walls")
        fbox(F, 8.0 * i + 2.3, -0.02, fz + 2.7, 3.4, 0.05, 0.12, M_TRIM, "BH_G_DoorHead_%d" % i, fo + "/Trim")
    for i in range(3):
        holes = [(1.5, 1.8, 2.5, 2.6), (5.5, 1.8, 6.5, 2.6)] if i < 2 else [(0.0, 0.0, 3.0, 2.6), (5.5, 1.8, 6.5, 2.6)]
        fwall(F, 8.0 * i, BW - t, fz, 8.0, g_h, t, holes, "north%d" % (2 if i == 2 else 0), M_RED, "BH_G_North_%d" % i, fo + "/Walls")
    for side, lx in (("W", t), ("E", BL)):
        for j in range(2):
            fwall(F, lx, t + j * (BW - 2 * t) / 2, fz, (BW - 2 * t) / 2, g_h, t, [(1.6, 1.8, 3.2, 2.6)], "gend", M_RED,
                  "BH_G_%s_%d" % (side, j), fo + "/Walls", yaw_off=90.0)
    # shore door: two open leaves folded against the inside of the wall (so the doorway stays a 3 m clear opening)
    fbox(F, 16.05, BW - t - 0.06, fz, 0.05, 0.06, 0.01, M_TRIM, "BH_DoorSill", fo + "/Trim")
    for i in range(3):
        fbox(F, 8.0 * i, 0.0, z1, 8.0, BW, slab, M_DECK, "BH_Slab_%d" % i, fo + "/Floor")
    # upper storey (clubroom): big lake windows, smaller shore windows
    for i in range(6):
        fwall(F, 4.0 * i, 0.0, z2, 4.0, u_h, t, [(0.6, 0.9, 3.4, 2.3)], "usouth", M_RED, "BH_U_South_%d" % i, fo + "/Walls")
        fbox(F, 4.0 * i + 0.6, 0.06, z2 + 0.9, 2.8, 0.03, 1.4, M_GLASS, "BH_U_SouthGlass_%d" % i, fo + "/Glass")
        fbox(F, 4.0 * i + 0.55, -0.06, z2 + 0.84, 2.9, 0.08, 0.06, M_TRIM, "BH_U_SouthSill_%d" % i, fo + "/Trim")
        fwall(F, 4.0 * i, BW - t, z2, 4.0, u_h, t, [(1.0, 1.0, 3.0, 2.2)], "unorth", M_RED, "BH_U_North_%d" % i, fo + "/Walls")
        fbox(F, 4.0 * i + 1.0, BW - t + 0.06, z2 + 1.0, 2.0, 0.03, 1.2, M_GLASS, "BH_U_NorthGlass_%d" % i, fo + "/Glass")
    for side, lx in (("W", t), ("E", BL)):
        for j in range(2):
            fwall(F, lx, t + j * (BW - 2 * t) / 2, z2, (BW - 2 * t) / 2, u_h, t, [(1.4, 0.9, 3.4, 2.2)], "uend", M_RED,
                  "BH_U_%s_%d" % (side, j), fo + "/Walls", yaw_off=90.0)
            gx = lx - t / 2 - 0.015
            fbox(F, gx, t + j * (BW - 2 * t) / 2 + 1.4, z2 + 0.9, 2.0, 0.03, 1.3, M_GLASS, "BH_U_%sGlass_%d" % (side, j),
                 fo + "/Glass", yaw_off=90.0)
    # flat roof deck (viewing deck, visibly empty: Hollis's preferred post) with fascia and a white timber rail
    for i in range(3):
        fbox(F, -0.2 + 8.133 * i, -0.2, z3, 8.133, BW + 0.4, 0.3, M_DECK, "BH_Roof_%d" % i, fo + "/Roof")
    rt = z3 + 0.3
    for nm, (lx, ly, sx, sy) in (("S", (-0.25, -0.25, BL + 0.5, 0.05)), ("N", (-0.25, BW + 0.2, BL + 0.5, 0.05)),
                                ("W", (-0.25, -0.2, 0.05, BW + 0.4)), ("E", (BL + 0.2, -0.2, 0.05, BW + 0.4))):
        fbox(F, lx, ly, z3 - 0.05, sx, sy, 0.4, M_TRIM, "BH_Fascia_%s" % nm, fo + "/Trim")
    k = 0
    for i in range(13):
        for ly in (-0.1, BW + 0.02):
            fbox(F, -0.1 + i * (BL + 0.12) / 12, ly, rt, 0.08, 0.08, 1.0, M_TRIM, "BH_RailPost_%02d" % k, fo + "/Rail"); k += 1
    for j in range(1, 5):
        for lx in (-0.1, BL + 0.02):
            fbox(F, lx, -0.1 + j * (BW + 0.12) / 5, rt, 0.08, 0.08, 1.0, M_TRIM, "BH_RailPost_%02d" % k, fo + "/Rail"); k += 1
    for z_, nm in ((rt + 0.95, "Top"), (rt + 0.5, "Mid")):
        fbox(F, -0.1, -0.1, z_, BL + 0.2, 0.08, 0.07, M_TRIM, "BH_Rail%s_S" % nm, fo + "/Rail")
        fbox(F, -0.1, BW + 0.02, z_, BL + 0.2, 0.08, 0.07, M_TRIM, "BH_Rail%s_N" % nm, fo + "/Rail")
        fbox(F, -0.1, -0.1, z_, BW + 0.2, 0.08, 0.07, M_TRIM, "BH_Rail%s_W" % nm, fo + "/Rail", yaw_off=90.0)
        fbox(F, BL + 0.1, -0.1, z_, BW + 0.2, 0.08, 0.07, M_TRIM, "BH_Rail%s_E" % nm, fo + "/Rail", yaw_off=90.0)
    # boat racks inside (dark interior reads through the open boat doors)
    for i in range(3):
        fbox(F, 8.0 * i + 1.0, 9.0, fz, 6.0, 0.6, 2.2, M_DARK, "BH_Rack_%d" % i, fo + "/Interior")
    # landing stage in front of the boat doors (low pontoon deck 0.45 above the water)
    for i in range(3):
        fbox(F, 8.0 * i + 0.2, -2.6, Lo.WATER_Z + 0.25, 7.6, 2.4, 0.2, M_DECK, "BH_Pontoon_%d" % i, fo + "/Pontoon")
        fbox(F, 8.0 * i + 0.4, -2.4, Lo.WATER_Z - 0.35, 7.2, 2.0, 0.6, M_CONC, "BH_PontoonFloat_%d" % i, fo + "/Pontoon")
    return F


# =========================================================================================== lido kiosk + cabins + flags
def kiosk(pz):
    cx, cy, KX, KY, yaw = Lo.KIOSK
    F = Frame(cx - KX / 2, cy - KY / 2, 0.0, yaw)    # front (serving hatches) on local y 0 = facing -Y (the beach)
    fo = "Lido/Kiosk"
    t = 0.12; H = 3.0; fz = pz + 0.2
    fbox(F, -0.2, -0.2, pz - 0.4, KX + 0.4, KY + 0.4, 0.6, M_CONC, "Kiosk_Slab", fo)
    for i in range(3):
        fwall(F, 4.0 * i, 0.0, fz, 4.0, H, t, [(0.5, 1.0, 3.5, 2.2)], "khatch", M_YEL, "Kiosk_Front_%d" % i, fo)
        fbox(F, 4.0 * i + 0.4, -0.35, fz + 0.95, 3.2, 0.45, 0.06, M_TRIM, "Kiosk_Counter_%d" % i, fo)
        fbox(F, 4.0 * i + 0.45, -1.1, fz + 2.35, 3.1, 1.1, 0.05, M_WHT, "Kiosk_Shutter_%d" % i, fo, pitch=-12.0)
        holes = [(1.5, 0.0, 2.5, 2.1)] if i == 2 else [(1.2, 1.4, 2.8, 2.2)]
        fwall(F, 4.0 * i, KY - t, fz, 4.0, H, t, holes, "kback%d" % (1 if i == 2 else 0), M_YEL, "Kiosk_Back_%d" % i, fo)
    fwall(F, t, t, fz, KY - 2 * t, H, t, [(1.8, 1.2, 4.0, 2.2)], "kend", M_YEL, "Kiosk_W", fo, yaw_off=90.0)
    fwall(F, KX, t, fz, KY - 2 * t, H, t, [], "kend", M_YEL, "Kiosk_E", fo, yaw_off=90.0)
    fbox(F, -0.3, -0.5, fz + H, KX + 0.6, KY + 0.8, 0.22, M_WHT, "Kiosk_Roof", fo)
    fbox(F, -0.32, -0.52, fz + H - 0.1, KX + 0.64, 0.05, 0.4, M_BLU, "Kiosk_Fascia", fo)
    fbox(F, 10.2, 4.2, fz + H + 0.22, 0.45, 0.45, 1.4, M_CORR, "Kiosk_GrillChimney", fo)
    # three flagpoles in front of the kiosk (flags from the helper's SM_Lake_Flag)
    for i, dx in enumerate((-4.0, 0.0, 4.0)):
        wx, wy, _ = F.w(KX / 2 + dx, -4.0)
        g = gz(wx, wy)
        GEN.append({"mesh": "SM_Lake_FlagPole_6m", "loc": [r2(wx), r2(wy), r2(g)], "rot": [0, 0, 0], "label": "Kiosk_FlagPole_%d" % i,
                    "folder": fo + "/Flags", "level": "Clutter"})
        GEN.append({"mesh": "SM_Lake_Flag", "loc": [r2(wx + 0.05), r2(wy), r2(g + 4.75)], "rot": [0, 0, 200.0], "label": "Kiosk_Flag_%d" % i,
                    "folder": fo + "/Flags", "level": "Clutter", "flag": ["blue", "white", "yellow"][i]})
    return F


def cabins(pz):
    fo = "Lido/Cabins"
    t = 0.08; H = 2.5; W = 2.0; D = 2.0
    for i, (cx, cy) in enumerate(Lo.CABINS):
        # door faces -X (the beach / lake): local frame yaw 90 -> local x along +Y, local y toward -X ... keep it simple:
        F = Frame(cx + D / 2, cy - W / 2, 0.0, 90.0)   # local x along world +Y (width), local y toward world -X (depth)
        fz = pz + 0.1
        fbox(F, -0.1, -0.1, pz - 0.3, W + 0.2, D + 0.2, 0.4, M_CONC, "Cabin%d_Base" % i, fo)
        fwall(F, 0.0, 0.0, fz, W, H, t, [], "cback", M_WHT, "Cabin%d_Back" % i, fo)
        fwall(F, 0.0, D - t, fz, W, H, t, [(0.5, 0.0, 1.5, 2.05)], "cfront", M_WHT, "Cabin%d_Front" % i, fo)
        fbox(F, 0.52, D - t + 0.01, fz + 0.02, 0.96, 0.04, 2.0, M_BLU if i % 2 == 0 else M_YEL, "Cabin%d_Door" % i, fo)
        fwall(F, t, t, fz, D - 2 * t, H, t, [], "cside", M_WHT, "Cabin%d_SideL" % i, fo, yaw_off=90.0)
        fwall(F, W, t, fz, D - 2 * t, H, t, [], "cside", M_WHT, "Cabin%d_SideR" % i, fo, yaw_off=90.0)
        fbox(F, -0.12, -0.12, fz + H, W + 0.24, D + 0.3, 0.1, M_BLU, "Cabin%d_Roof" % i, fo, pitch=0.0)


# =========================================================================================== tool shed
def tool_shed(pz):
    cx, cy, yaw = Lo.TOOL_SHED
    SX, SY = 4.0, 3.0
    F = Frame(0, 0, 0, yaw)
    ox, oy, _ = F.w(-SX / 2, -SY / 2)
    F = Frame(cx + ox, cy + oy, 0.0, yaw)
    fo = "Meadow/ToolShed"
    t = 0.1; H = 2.3; fz = pz + 0.15
    fbox(F, -0.1, -0.1, pz - 0.3, SX + 0.2, SY + 0.2, 0.45, M_CONC, "Shed_Base", fo)
    fwall(F, 0.0, 0.0, fz, SX, H, t, [(1.2, 0.0, 2.8, 2.0)], "sfront", M_RAW, "Shed_Front", fo)
    fbox(F, 1.22, -0.35, fz + 0.02, 0.78, 0.05, 1.95, M_RAW, "Shed_DoorLeafL", fo, yaw_off=-60.0)
    fwall(F, 0.0, SY - t, fz, SX, H + 0.35, t, [], "sback", M_RAW, "Shed_Back", fo)
    fwall(F, t, t, fz, SY - 2 * t, H, t, [(1.0, 1.1, 1.9, 1.7)], "sside", M_RAW, "Shed_SideL", fo, yaw_off=90.0)
    fwall(F, SX, t, fz, SY - 2 * t, H, t, [], "sside2", M_RAW, "Shed_SideR", fo, yaw_off=90.0)
    fbox(F, -0.2, -0.35, fz + H + 0.05, SX + 0.4, SY + 0.6, 0.04, M_CORR, "Shed_Roof", fo, roll=-6.5)
    GEN.append({"mesh": "SM_Lake_Mower", "loc": [Lo.MOWER[0], Lo.MOWER[1], r2(gz(*Lo.MOWER[:2]))], "rot": [0, 0, Lo.MOWER[2]],
                "label": "Mower", "folder": "Meadow/ToolShed", "level": "Clutter"})


# =========================================================================================== hunter's stand
def hunters_stand():
    sx_, sy_ = Lo.HUNTERS_STAND
    yaw = math.degrees(math.atan2(0.0 - sy_, 0.0 - sx_)) + 180.0   # local -X faces the post (front = shooting window)
    fo = "Forest/HuntersStand"
    S = 2.0; leg = 0.14
    F0 = Frame(0, 0, 0, yaw)
    ox, oy, _ = F0.w(-S / 2, -S / 2)
    F = Frame(sx_ + ox, sy_ + oy, 0.0, yaw)
    gs = [gz(*F.w(lx, ly)[:2]) for lx, ly in ((0, 0), (S, 0), (0, S), (S, S))]
    pz = max(gs) + 4.0
    for i, (lx, ly) in enumerate(((0.0, 0.0), (S - leg, 0.0), (0.0, S - leg), (S - leg, S - leg))):
        wx, wy, _ = F.w(lx + leg / 2, ly + leg / 2)
        g = gz(wx, wy)
        fbox(F, lx, ly, g - 0.4, leg, leg, pz - g + 0.4, M_PILE, "Stand_Leg_%d" % i, fo)
    for i, z_ in enumerate((1.3, 2.6)):
        g = min(gs)
        fbox(F, 0.0, -0.02, pz - z_, S, 0.05, 0.1, M_PILE, "Stand_BraceS_%d" % i, fo)
        fbox(F, 0.0, S - 0.03, pz - z_, S, 0.05, 0.1, M_PILE, "Stand_BraceN_%d" % i, fo)
    fbox(F, -0.1, -0.1, pz, S + 0.2, S + 0.2, 0.08, M_RAW, "Stand_Floor", fo)
    t = 0.05; H = 1.9; fz = pz + 0.08
    # front (local -X side) with a 0.45 m viewing slot; sides with slots; back with the hatch
    fwall(F, t, 0.0, fz, S, H, t, [(0.2, 1.0, S - 0.2, 1.45)], "hfront", M_RAW, "Stand_Front", fo, yaw_off=90.0)
    fwall(F, S, 0.0, fz, S, H, t, [(0.6, 0.0, 1.4, 1.6)], "hback", M_RAW, "Stand_Back", fo, yaw_off=90.0)
    fwall(F, t, 0.0, fz, S - 2 * t, H, t, [(0.3, 1.0, 1.6, 1.45)], "hside", M_RAW, "Stand_SideS", fo)
    fwall(F, t, S - t, fz, S - 2 * t, H, t, [(0.3, 1.0, 1.6, 1.45)], "hside", M_RAW, "Stand_SideN", fo)
    fbox(F, -0.35, -0.3, fz + H, S + 0.7, S + 0.6, 0.05, M_CORR, "Stand_Roof", fo, roll=0.0, pitch=8.0)
    # ladder at the back (local +X), leaning
    lad_len = (pz - min(gs)) / math.cos(math.radians(15))
    for i, ly in enumerate((0.55, 1.35)):
        wx, wy, _ = F.w(S + 0.1, ly)
        fbox(Frame(wx, wy, 0.0, yaw), 0.0, 0.0, min(gs) - 0.2, 0.07, 0.07, lad_len + 0.4, M_PILE, "Stand_LadderRail_%d" % i, fo, pitch=-15.0)
    return pz


# =========================================================================================== kit buildings + props
def kit_buildings():
    # hotel: belvedere terrace (local (40, -6..2), top z 16.0) with the post at local (40, -5.2) = world origin
    KIT.append({"spec": {"type": "hotel", "origin": [-5.2, -40.0, 0.0], "yaw": 90, "depth": 20.0, "colour": "cream", "weathering": 1,
                         "seed": 3, "label": "Hotel"}, "folder": "Hotel", "level": "Structures"})
    vx, vy, vw, vd = Lo.VILLA
    KIT.append({"spec": {"type": "D", "bays": 4, "storeys": 2, "origin": [vx - vd / 2, vy + vw / 2, r2(gz(vx, vy))], "yaw": -90,
                         "depth": vd, "roof": "hip", "colour": "white", "corner": "left", "weathering": 0, "seed": 11, "label": "Villa"},
                "folder": "FarShore/Villa", "level": "Structures"})


def kit_props():
    P = KIT_PROPS
    # promenade: benches facing the lake every 12 m, lamps every 16 m (land side of the walk)
    for y in np.arange(-88.0, 18.0, 12.0):
        if -16.0 < y < 16.0:
            continue
        P.append({"name": "bench", "loc": [96.0, float(y), Lo.PROM_Z], "yaw": 90.0, "folder": "Promenade/Benches", "level": "Clutter"})
    for y in np.arange(-92.0, 20.0, 16.0):
        P.append({"name": "lamp_post", "loc": [94.0, float(y), Lo.PROM_Z], "yaw": 0.0, "folder": "Promenade/Lamps", "level": "Clutter",
                  "tags": ["BR_Practical"]})
    # park: benches along the cross walks facing the axis, lamps along the axis walk
    for x in (24.0, 48.0, 64.0, 80.0):
        for side in (-1, 1):
            y = side * 31.8
            P.append({"name": "bench", "loc": [x, y, r2(gz(x, y))], "yaw": 0.0 if side > 0 else 180.0, "folder": "Park/Benches", "level": "Clutter"})
    for x in (20.0, 44.0, 60.0, 76.0, 90.0):
        for side in (-1, 1):
            y = side * 2.4
            P.append({"name": "lamp_post", "loc": [x, y, r2(gz(x, y))], "yaw": 0.0, "folder": "Park/Lamps", "level": "Clutter",
                      "tags": ["BR_Practical"]})
    # vehicles: coaches on the lay-by, motorcade SUVs on the south drive, the team car behind the boathouse
    for i, (x, y, yaw) in enumerate(Lo.COACHES):
        P.append({"name": "coach", "loc": [x, y, r2(gz(x, y))], "yaw": yaw, "folder": "Vehicles/Coaches", "level": "Clutter"})
    for i, (x, y) in enumerate(Lo.SUVS):
        P.append({"name": "car_suv", "loc": [x, y, r2(gz(x, y))], "yaw": 180.0 - 3.0, "folder": "Vehicles/Motorcade", "level": "Clutter"})
    x, y, yaw = Lo.TEAM_CAR
    P.append({"name": "car_estate", "loc": [x, y, r2(gz(x, y))], "yaw": yaw, "folder": "Vehicles/TeamCar", "level": "Clutter"})
    # hotel forecourt / car park: a few parked cars
    for i, (x, y, yaw) in enumerate(((-30.0, -24.0, 90.0), (-33.0, -24.0, 90.0), (-39.0, -24.0, 90.0), (-30.0, -56.0, -90.0),
                                     (-36.0, -56.0, -90.0), (-42.0, -56.0, -90.0))):
        P.append({"name": ["car_sedan", "car_estate", "car_sedan", "van", "car_suv", "car_sedan"][i], "loc": [x, y, r2(gz(x, y))],
                  "yaw": yaw, "folder": "Vehicles/CarPark", "level": "Clutter"})


def gen_props():
    # boats (waterline pivot at the lake level)
    for i, (x, y, yaw) in enumerate(Lo.ROWING_BOATS):
        GEN.append({"mesh": "SM_Lake_RowingBoat", "loc": [x, y, Lo.WATER_Z], "rot": [0, 0, yaw], "label": "RowingBoat_%d" % i,
                    "folder": "Boats/Rowing", "level": "Clutter", "float": True})
    for i, (x, y, yaw) in enumerate(Lo.DINGHIES):
        GEN.append({"mesh": "SM_Lake_Dinghy", "loc": [x, y, Lo.WATER_Z], "rot": [0, 0, yaw], "label": "Dinghy_%d" % i,
                    "folder": "Boats/Dinghies", "level": "Clutter", "float": True})
        GEN.append({"mesh": "SM_Lake_Buoy", "loc": [x + 3.5 * math.cos(math.radians(yaw)), y + 3.5 * math.sin(math.radians(yaw)), Lo.WATER_Z],
                    "rot": [0, 0, 0], "label": "Buoy_%d" % i, "folder": "Boats/Dinghies", "level": "Clutter", "float": True})
    x, y, yaw = Lo.POLICE_LAUNCH
    GEN.append({"mesh": "SM_Lake_Launch", "loc": [x, y, Lo.WATER_Z], "rot": [0, 0, yaw], "label": "PatrolLaunch", "folder": "Boats/Launch",
                "level": "Clutter", "float": True})
    # meadow: hay bales (the third bale = HAY_BALES[2]), axis roughly along the mowing direction
    for i, (x, y) in enumerate(Lo.HAY_BALES):
        g = gz(x, y)
        gx = gz(x + 0.6, y) - gz(x - 0.6, y); gy = gz(x, y + 0.6) - gz(x, y - 0.6)
        GEN.append({"mesh": "SM_Lake_HayBale", "loc": [x, y, r2(g - 0.08)], "rot": [r2(math.degrees(math.atan2(gy, 1.2))), r2(-math.degrees(math.atan2(gx, 1.2))), 30.0 + 17.0 * i],
                    "label": "HayBale_%d" % (i + 1), "folder": "Meadow/HayBales", "level": "Clutter", "lod0": True})
    # campsite
    for i, (x, y, yaw) in enumerate(Lo.CARAVANS):
        GEN.append({"mesh": "SM_Lake_Caravan", "loc": [x, y, r2(gz(x, y))], "rot": [0, 0, yaw], "label": "Caravan_%d" % i,
                    "folder": "FarShore/Campsite", "level": "Clutter"})
    for i, (x, y, yaw) in enumerate(Lo.TENTS):
        GEN.append({"mesh": ["SM_Lake_Tent_Ridge", "SM_Lake_Tent_Dome"][i % 2], "loc": [x, y, r2(gz(x, y))], "rot": [0, 0, yaw],
                    "label": "Tent_%d" % i, "folder": "FarShore/Campsite", "level": "Clutter"})
    # park fountain (8 rim segments + centre + floor + water)
    fx, fy, fr = Lo.FOUNTAIN
    g = gz(fx, fy)
    for i in range(8):
        GEN.append({"mesh": "SM_Lake_Fountain_RimSeg", "loc": [fx, fy, r2(g)], "rot": [0, 0, 45.0 * i], "label": "Fountain_Rim_%d" % i,
                    "folder": "Park/Fountain", "level": "Structures"})
    for m, nm in (("SM_Lake_Fountain_Centre", "Centre"), ("SM_Lake_Fountain_Floor", "Floor"), ("SM_Lake_Fountain_Water", "Water")):
        GEN.append({"mesh": m, "loc": [fx, fy, r2(g)], "rot": [0, 0, 0], "label": "Fountain_" + nm, "folder": "Park/Fountain",
                    "level": "Structures", "coll": "none" if nm == "Water" else "auto"})
    # promenade railing on the quay coping (panels of 2.5 m along each quay polyline, 0.25 m in from the water face)
    k = 0
    for pl in Lo.QUAY:
        for i in range(len(pl) - 1):
            a, b = pl[i], pl[i + 1]
            dx, dy = b[0] - a[0], b[1] - a[1]; L = math.hypot(dx, dy)
            ux, uy = dx / L, dy / L
            nx, ny = -uy, ux                       # left = land
            if Lo.point_in_poly((a[0] + b[0]) / 2 + nx * 1.5, (a[1] + b[1]) / 2 + ny * 1.5, Lo.LAKE):
                nx, ny = -nx, -ny
            n = max(1, int(round(L / 2.5)))
            sc = L / n / 2.5
            yaw = math.degrees(math.atan2(dy, dx))
            for j in range(n):
                px = a[0] + ux * (L * j / n) + nx * 0.25; py = a[1] + uy * (L * j / n) + ny * 0.25
                GEN.append({"mesh": "SM_Lake_Railing_2m5", "loc": [r2(px), r2(py), Lo.QUAY_TOP], "rot": [0, 0, r2(yaw)],
                            "scale": [r2(sc), 1.0, 1.0], "label": "Railing_%03d" % k, "folder": "Promenade/Railing", "level": "Clutter"})
                k += 1
    return k


if __name__ == "__main__":
    nq = quay()
    pl = pier()
    boathouse()
    kiosk(gz(*Lo.KIOSK[:2]))
    cabins(gz(356.5, 52.5))
    tool_shed(gz(*Lo.TOOL_SHED[:2]))
    stand_z = hunters_stand()
    kit_buildings(); kit_props()
    nr = gen_props()
    json.dump({"meshes": MESHES, "actors": ACTORS, "kit": KIT, "kit_props": KIT_PROPS, "gen": GEN},
              open(os.path.join(OUT, "structs.json"), "w"), indent=0)
    print("STRUCTS meshes %d actors %d kit %d props %d gen %d (quay segs %d, pier %.1f m, railing %d, stand floor %.2f)"
          % (len(MESHES), len(ACTORS), len(KIT), len(KIT_PROPS), len(GEN), nq, pl, nr, stand_z))
