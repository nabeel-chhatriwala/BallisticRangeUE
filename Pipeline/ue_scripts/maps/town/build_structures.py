# W14 TOWN step 5 (ue-py): Town_Structures = every building (KIT kit.py: rows round the square, Station Avenue, Mill
# Street, town hall + clock tower, station, roof massing) + TOWN's own pieces: town-hall podium and steps, kerbs, clock
# faces (town-hall tower x4, station attic clock; hands at 10:30 = both missions' time), the council chamber room.
# Re-run safe: clears its own actors (tag BRTown / outliner folder Town/...) first. Writes data/buildings.json
# (specs + kit.building_info: footprints, eaves, anchors) for the clutter / dress / light steps.
import json, math, sys, unreal
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/town')
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/kit')
import townlib as K
import town_layout as T
import town_buildings as TB
import kit

L = K.L
CUBE = '/Engine/BasicShapes/Cube'
CYL = '/Engine/BasicShapes/Cylinder'
MD = K.ASSETS + '/Materials/'
F = 'Town/Structures'


def box(x0, x1, y0, y1, z0, z1, mat, label, folder=F, collision='BlockAll', shadow=True, tags=()):
    # engine cube: 1 m, pivot at its centre
    return K.spawn_mesh(CUBE, (x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2, 0.0, label, folder,
                        ((x1 - x0), (y1 - y0), (z1 - z0)), [MD + mat], collision, cast_shadow=shadow, tags=tags)


def oriented(mesh, c, xaxis, zaxis, scale, mat, label, folder=F, collision='BlockAll', shadow=True):
    rot = unreal.MathLibrary.make_rot_from_xz(unreal.Vector(*xaxis), unreal.Vector(*zaxis))
    a = K.spawn_mesh(mesh, c[0], c[1], c[2], 0.0, label, folder, scale, [MD + mat], collision, cast_shadow=shadow)
    a.set_actor_rotation(rot, False)
    return a


def clock(cx, cy, cz, n, dia, label, folder=F + '/Clocks'):
    """clock face disc + bezel + hour / minute hands at 10:30 on a wall facing n (horizontal unit vector)"""
    up = (0.0, 0.0, 1.0)
    f = (-n[0], -n[1], 0.0)                                      # viewer's forward
    right = (f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0])
    side = (n[1], -n[0], 0.0)
    c = (cx + n[0] * 0.05, cy + n[1] * 0.05, cz)
    oriented(CYL, (cx + n[0] * 0.02, cy + n[1] * 0.02, cz), side, n, (dia + 0.25, dia + 0.25, 0.06), 'MI_Town_Brass_Gilt',
             label + '_Bezel_brass', folder)
    oriented(CYL, c, side, n, (dia, dia, 0.06), 'MI_Town_Glass_ClockFace', label + '_Face_glass', folder)
    for nm, ang, ln, w in (('Hour', 315.0, dia * 0.30, 0.09), ('Minute', 180.0, dia * 0.44, 0.06)):
        a = math.radians(ang)
        d = tuple(up[k] * math.cos(a) + right[k] * math.sin(a) for k in range(3))
        hc = (c[0] + n[0] * 0.06 + d[0] * ln * 0.4, c[1] + n[1] * 0.06 + d[1] * ln * 0.4, c[2] + d[2] * ln * 0.4)
        oriented(CUBE, hc, d, n, (ln, w, 0.03), 'MI_Town_Steel_Dark', '%s_%sHand_steel' % (label, nm), folder, 'NoCollision')


# ------------------------------------------------------------------------------------------- level
w = K.open_level('Town_Structures')
K.clear(only_tag=True)
kit.clear_folder('Town')
specs, fillers = TB.plan()
bad = TB.check(specs)
for m in bad:
    L('TOWNS CHECK %s' % m)
info = []
nact = 0
for s in specs:
    sp = {k: v for k, v in s.items() if not k.startswith('_')}
    acts = kit.place_building(sp, 'Town/Buildings/' + s['_seg'])
    for a in acts:
        a.tags = list(a.tags) + [K.TAG]
    nact += len(acts)
    bi = kit.building_info(sp)
    bi.update(spec=sp, seg=s['_seg'], label=sp['label'], actors=len(acts))
    info.append(bi)
L('TOWNS buildings %d actors %d' % (len(specs), nact))
for f in fillers:
    yaw = math.radians(f['yaw'])
    # filler wall between a run's last house and the next run (plain render), centred on the facade line
    dx, dy = math.cos(yaw), math.sin(yaw)
    nx, ny = f['face']
    cx, cy = f['x'] - nx * f['d'] / 2, f['y'] - ny * f['d'] / 2
    hw = abs(dx) * f['w'] / 2 + abs(nx) * f['d'] / 2
    hd = abs(dy) * f['w'] / 2 + abs(ny) * f['d'] / 2
    box(cx - hw, cx + hw, cy - hd, cy + hd, 0.0, f['h'], 'MI_Town_Masonry_Render', f['name'] + '_masonry')

# town hall podium (0.3 m) + two 0.15 m treads along the arcade front
x0, x1, y0, y1 = T.TOWNHALL
box(x0, x1, y0, y1, -0.4, TB.TOWNHALL_Z, 'MI_Town_Stone_GraniteDark', 'Town_TownHall_Podium_stone')
sx0, sx1, sy0, sy1 = T.TOWNHALL_STEPS
mid = (sx0 + sx1) / 2
box(sx0, mid, sy0, sy1, -0.3, TB.TOWNHALL_Z, 'MI_Town_Stone_Granite', 'Town_TownHall_Step2_stone')
box(mid, sx1, sy0, sy1, -0.3, TB.TOWNHALL_Z / 2, 'MI_Town_Stone_Granite', 'Town_TownHall_Step1_stone')

# kerbs: granite, 0.3 m wide, top 5 mm above the walk, set on the walk edge of every kerb line, <= 3 m stones
nk = 0
for (ax, ay, bx, by) in T.KERBS:
    ln = math.hypot(bx - ax, by - ay)
    ux, uy = (bx - ax) / ln, (by - ay) / ln
    px, py = -uy, ux
    mx, my = (ax + bx) / 2, (ay + by) / 2
    zl = T.street_z(mx + px * 0.6, my + py * 0.6); zr = T.street_z(mx - px * 0.6, my - py * 0.6)
    sgn = 1.0 if zl < zr else -1.0                     # toward the road (lower side)
    n = max(1, int(math.ceil(ln / 3.0)))
    for i in range(n):
        t0, t1 = i / n * ln, (i + 1) / n * ln
        cx0, cy0 = ax + ux * t0 + px * sgn * 0.0, ay + uy * t0 + py * sgn * 0.0
        cx1, cy1 = ax + ux * t1 + px * sgn * 0.3, ay + uy * t1 + py * sgn * 0.3
        box(min(cx0, cx1), max(cx0, cx1), min(cy0, cy1), max(cy0, cy1), -0.35, 0.005, 'MI_Town_Stone_Granite',
            'Town_Kerb_%03d_stone' % nk, F + '/Kerbs')
        nk += 1
L('TOWNS kerbs %d' % nk)

# clocks: town-hall tower (clock stage 5.2 m square centred on the tower, faces at z 28 + podium)
tx, ty = T.CLOCK_TOWER[0], T.CLOCK_TOWER[1]
cz = 28.0 + TB.TOWNHALL_Z
for k, n in enumerate(((1, 0), (-1, 0), (0, 1), (0, -1))):
    clock(tx + n[0] * 2.6, ty + n[1] * 2.6, cz, (n[0], n[1], 0.0), 3.0, 'Town_TowerClock_%d' % k)
# station: attic block over the centre of the facade + clock (facade x = 230 facing -X)
box(229.7, 231.6, 10.4, 17.6, 9.2, 13.8, 'MI_Town_Stone_Limestone', 'Town_Station_Attic_stone')
box(229.5, 231.8, 10.2, 17.8, 13.8, 14.1, 'MI_Town_Stone_Limestone', 'Town_Station_AtticCap_stone')
sc = T.STATION['clock']
clock(229.7, 14.0, 11.6, (-1.0, 0.0, 0.0), 2.4, 'Town_StationClock')

# council chamber (town hall piano nobile behind the balcony: kit balcony = world x -4..-2.6, y 11.8..20.6, floor top
# z 4.9 = podium 0.3 + ground storey 4.6). Varga broadcasts from (-6, 14) facing the camera (curfew dress), her back to
# the window: a silhouette in the lit window from the square.
Z0 = TB.TOWNHALL_Z + 4.6
Z1 = Z0 + 4.2 - 0.25
CF = F + '/CouncilChamber'
box(-14.2, -14.0, 10.8, 20.6, Z0, Z1, 'MI_Town_Wood_Panel', 'Town_Council_BackWall_wood', CF)
box(-14.0, -4.5, 10.6, 10.8, Z0, Z1, 'MI_Town_Wood_Panel', 'Town_Council_SideWallS_wood', CF)
box(-14.0, -4.5, 20.6, 20.8, Z0, Z1, 'MI_Town_Wood_Panel', 'Town_Council_SideWallN_wood', CF)
box(-14.0, -4.5, 10.8, 20.6, Z0 + 0.0, Z0 + 0.03, 'MI_Town_Fabric_Red', 'Town_Council_Carpet_fabric', CF, 'NoCollision')
box(-13.4, -12.0, 11.6, 19.8, Z0 + 0.03, Z0 + 0.78, 'MI_Town_Wood_Table', 'Town_Council_Table_wood', CF)
box(-13.98, -13.9, 14.2, 17.2, Z0 + 1.0, Z0 + 3.5, 'MI_Town_Fabric_Blue', 'Town_Council_Banner_fabric', CF, 'NoCollision')
box(-13.9, -13.86, 14.2, 17.2, Z0 + 2.1, Z0 + 2.4, 'MI_Town_Fabric_Ochre', 'Town_Council_BannerStripe_fabric', CF, 'NoCollision')
box(-9.6, -9.4, 15.6, 15.8, Z1 - 0.9, Z1 - 0.02, 'MI_Town_Brass_Gilt', 'Town_Council_ChandelierRod_brass', CF, 'NoCollision')
box(-10.1, -8.9, 15.1, 16.3, Z1 - 1.2, Z1 - 0.9, 'MI_Town_Brass_Gilt', 'Town_Council_Chandelier_brass', CF, 'NoCollision')

K.save_level('Town_Structures')
json.dump({'buildings': info, 'fillers': fillers}, open(K.DATA + '/buildings.json', 'w'), indent=1)
L('TOWNS_DONE buildings=%d' % len(specs))
