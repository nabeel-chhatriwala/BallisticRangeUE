# W14 TOWN step 8 (ue-py): the two dress sublevels (not initially loaded; CORE streams one per mission).
#   Town_Dress_fair    (m2, Veterans' Day fair 10:30): market stalls, bandstand, bunting fans from the memorial,
#                      magnetometer tents at the square entrances, press riser, bike-rack barriers, first-aid tent,
#                      motorcade (2 SUVs + police van) in Bell Lane, fair posters.
#   Town_Dress_curfew  (m6, election eve 22:30): ISD vans with light bars (+1 unshadowed point light each), ANN
#                      satellite truck with a work light, delivery van (Cardinal cover), curfew notices, shop shutters
#                      down, leftover bunting, the broadcast camera + LED panels in the council chamber.
# Story props (rope line, podium, banner, BBQ canopy, Jersey barriers) stay mission spawnables (not here).
# Each dress is corridor-checked against its own mission's AI corridors only.
import json, math, random, sys, unreal
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/town')
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/kit')
import townlib as K
import town_layout as T
import kit
import kit_layout as KL

L = K.L
CUBE = '/Engine/BasicShapes/Cube'
CYL = '/Engine/BasicShapes/Cylinder'
CONE = '/Engine/BasicShapes/Cone'
PLANE = '/Engine/BasicShapes/Plane'
MD = K.ASSETS + '/Materials/'
LDIR = K.ASSETS + '/Lighting'
AT = unreal.AssetToolsHelpers.get_asset_tools()
MEL = unreal.MaterialEditingLibrary
CAT = kit.catalog()['props']
B = json.load(open(K.DATA + '/buildings.json'))['buildings']
STATE = {'mission': 'm2', 'folder': 'Town/Dress', 'placed': 0, 'skipped': []}


def corridors():
    return {k: v for k, v in T.CORRIDORS.items() if k.startswith(STATE['mission'])}


def clear_ok(name, x, y, margin=0.1, allow=()):
    sx, sy, _ = CAT[name]['size'] if name in CAT else (name[0], name[1], 0)
    r = 0.5 * math.hypot(sx, sy)
    for cname, pts in corridors().items():
        if cname in allow:
            continue
        for a, b in zip(pts[:-1], pts[1:]):
            if T.seg_dist(x, y, a, b) < T.CORRIDOR_HALF + r * 0.8 + margin:
                return False
    return True


def prop(name, x, y, yaw, sub, z=None, scale=1.0, check=True, allow=()):
    if check and not clear_ok(name, x, y, allow=allow):
        STATE['skipped'].append((name, round(x, 1), round(y, 1))); return None
    zz = K.gz(x, y) if z is None else z
    a = kit.place_prop(name, [x, y, zz], yaw, STATE['folder'] + '/' + sub, scale)
    if a is not None:
        a.tags = list(a.tags) + [K.TAG]
        STATE['placed'] += 1
    return a


def box(x0, x1, y0, y1, z0, z1, mat, label, sub, collision='BlockAll', shadow=True):
    STATE['placed'] += 1
    return K.spawn_mesh(CUBE, (x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2, 0.0, label, STATE['folder'] + '/' + sub,
                        ((x1 - x0), (y1 - y0), (z1 - z0)), [mat if not isinstance(mat, str) or mat.startswith('/') else MD + mat],
                        collision, cast_shadow=shadow)


def oriented(mesh, c, rot, scale, mat, label, sub, collision='BlockAll', shadow=True):
    a = K.spawn_mesh(mesh, c[0], c[1], c[2], 0.0, label, STATE['folder'] + '/' + sub, scale,
                     [mat if not isinstance(mat, str) or mat.startswith('/') else MD + mat], collision, cast_shadow=shadow)
    a.set_actor_rotation(rot, False)
    STATE['placed'] += 1
    return a


def add_component(actor, cls, name):
    so = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    root = so.k2_gather_subobject_data_for_instance(actor)[0]
    h, fail = so.add_new_subobject(unreal.AddNewSubobjectParams(parent_handle=root, new_class=cls))
    so.rename_subobject(h, unreal.Text(name))
    return unreal.SubobjectDataBlueprintFunctionLibrary.get_object(unreal.SubobjectDataBlueprintFunctionLibrary.get_data(h))


def V3(*a):
    return unreal.Vector(*a)


def bunting(label, p0, p1, sag, colours, sub, spacing=0.55, droop=0.0):
    """one string of diamond pennants between p0 and p1 (x, y, z m): one actor, ISM per colour + rope, no collision"""
    a = K.eas.spawn_actor_from_class(unreal.Actor, V3(0, 0, 0))
    K.tagged(a, label + '_flag', STATE['folder'] + '/' + sub)
    ln = math.dist(p0[:2], p1[:2])
    n = max(2, int(ln / spacing))
    d = ((p1[0] - p0[0]) / ln, (p1[1] - p0[1]) / ln, 0.0)
    nrm = (-d[1], d[0], 0.0)
    pts = []
    for i in range(n + 1):
        t = i / n
        z = p0[2] + (p1[2] - p0[2]) * t - sag * 4 * t * (1 - t) - droop * (t ** 3)
        pts.append((p0[0] + (p1[0] - p0[0]) * t, p0[1] + (p1[1] - p0[1]) * t, z))
    rope = add_component(a, unreal.InstancedStaticMeshComponent, 'Rope')
    rope.set_static_mesh(unreal.load_asset(CUBE))
    rope.set_material(0, unreal.load_asset(MD + 'MI_Town_Fabric_White'))
    rope.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
    rope.set_editor_property('cast_shadow', False)
    xs = []
    for q0, q1 in zip(pts[:-1], pts[1:]):
        v = V3((q1[0] - q0[0]) * 100, (q1[1] - q0[1]) * 100, (q1[2] - q0[2]) * 100)
        sl = v.length() / 100.0
        xs.append(unreal.Transform(K.cm((q0[0] + q1[0]) / 2, (q0[1] + q1[1]) / 2, (q0[2] + q1[2]) / 2),
                                   unreal.MathLibrary.make_rot_from_x(v), V3(sl, 0.012, 0.012)))
    rope.add_instances(xs, False, True)
    comps = []
    for ci, col in enumerate(colours):
        c = add_component(a, unreal.InstancedStaticMeshComponent, 'Flags%d' % ci)
        c.set_static_mesh(unreal.load_asset(CUBE))
        c.set_material(0, unreal.load_asset(MD + col))
        c.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
        comps.append([c, []])
    x45 = (d[0] * 0.7071, d[1] * 0.7071, 0.7071)
    rot = unreal.MathLibrary.make_rot_from_xy(V3(*x45), V3(*nrm))
    for i, q in enumerate(pts[1:-1]):
        comps[i % len(comps)][1].append(unreal.Transform(K.cm(q[0], q[1], q[2] - 0.17), rot, V3(0.24, 0.006, 0.24)))
    for c, xs in comps:
        c.add_instances(xs, False, True)
    STATE['placed'] += 1
    return a


def poster(mat, c, face, w, h, label, sub):
    """printed sheet on /Engine/BasicShapes/Plane (1 m, normal +Z) facing 'face' (horizontal unit vector)"""
    tang = (face[1], -face[0], 0.0)
    rot = unreal.MathLibrary.make_rot_from_zx(V3(face[0], face[1], 0.0), V3(*tang))
    return oriented(PLANE, (c[0] + face[0] * 0.015, c[1] + face[1] * 0.015, c[2]), rot, (w, h, 1.0), mat, label, sub,
                    'NoCollision', shadow=False)


def glow_mi(name, color, intensity):
    path = LDIR + '/' + name
    mi = unreal.load_asset(path) if K.eal.does_asset_exist(path) else \
        AT.create_asset(name, LDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, unreal.load_asset(LDIR + '/M_Town_Glow'))
    MEL.set_material_instance_vector_parameter_value(mi, 'Color', unreal.LinearColor(color[0], color[1], color[2], 1))
    MEL.set_material_instance_scalar_parameter_value(mi, 'Intensity', intensity)
    K.save_asset(mi)
    return mi


def point_light(x, y, z, lumens, color, radius, label, sub):
    a = K.eas.spawn_actor_from_class(unreal.PointLight, K.cm(x, y, z))
    K.tagged(a, label, STATE['folder'] + '/' + sub, ['BR_Practical'])
    c = a.point_light_component
    c.set_editor_property('intensity_units', unreal.LightUnits.LUMENS)
    c.set_editor_property('intensity', lumens)
    c.set_editor_property('light_color', unreal.Color(int(color[2] * 255), int(color[1] * 255), int(color[0] * 255), 255))
    c.set_editor_property('attenuation_radius', radius * 100)
    c.set_editor_property('cast_shadows', False)
    c.set_editor_property('mobility', unreal.ComponentMobility.MOVABLE)
    return a


def spot_light(x, y, z, to, lumens, temp, radius, outer, label, sub):
    a = K.eas.spawn_actor_from_class(unreal.SpotLight, K.cm(x, y, z))
    K.tagged(a, label, STATE['folder'] + '/' + sub, ['BR_Practical'])
    a.set_actor_rotation(unreal.MathLibrary.make_rot_from_x(V3((to[0] - x) * 100, (to[1] - y) * 100, (to[2] - z) * 100)), False)
    c = a.spot_light_component
    c.set_editor_property('intensity_units', unreal.LightUnits.LUMENS)
    c.set_editor_property('intensity', lumens)
    c.set_editor_property('use_temperature', True); c.set_editor_property('temperature', temp)
    c.set_editor_property('attenuation_radius', radius * 100)
    c.set_editor_property('outer_cone_angle', outer); c.set_editor_property('inner_cone_angle', outer * 0.6)
    c.set_editor_property('cast_shadows', False)
    c.set_editor_property('mobility', unreal.ComponentMobility.MOVABLE)
    return a


def shopfronts(segs):
    """world boxes of the ground-floor shopfront bays (arcade inner wall or front) of the rows in segs"""
    out = []
    for b in B:
        if b['seg'] not in segs:
            continue
        sp = b['spec']
        bl, pieces = KL.layout(sp, warn=lambda m: None)
        for p in pieces:
            if p.get('storey') != 0 or p.get('kind') not in ('g_shopfront', 'shopfront') or p.get('facade') not in ('front', 'arcade_in'):
                continue
            o = p['o']; sx, sy, sz = p['size']
            corners = [KL.to_world(sp['origin'], sp['yaw'], (o[0] + u, o[1] - 0.09, 0.0)) for u in (0.35, sx - 0.35)]
            corners += [KL.to_world(sp['origin'], sp['yaw'], (o[0] + u, o[1] - 0.03, 0.0)) for u in (0.35, sx - 0.35)]
            xs = [c[0] for c in corners]; ys = [c[1] for c in corners]
            out.append((min(xs), max(xs), min(ys), max(ys), sp['origin'][2] + 0.02, sp['origin'][2] + min(sz - 0.9, 3.1), b['label']))
    return out


# ==================================================================================================== FAIR (m2)
def build_fair():
    STATE.update(mission='m2', folder='Town/Dress/Fair')
    w = K.open_level('Town_Dress_fair')
    K.clear(only_tag=False)
    kit.clear_folder('Town')
    r = random.Random(2)
    # market stalls along the south side (x 12..56, y -16..-10), awnings facing the square (+Y)
    x = 13.6
    while x < 47.5:
        if not (17.5 < x < 22.5):                       # advertising column at (20, -12)
            prop('market_stall', x, -13.0, 180.0, 'Stalls')
        x += 3.4
    for x in (24.0, 34.2, 44.4):
        prop('market_stall', x, -8.2, 0.0, 'Stalls')     # a back-to-back second row (faces the arcade side)
    prop('event_tent', 50.0, -16.0, 0.0, 'FirstAid')     # first-aid tent (m2 'first_aid')
    prop('screening_table', 50.0, -16.6, 0.0, 'FirstAid')
    # press riser (18, -4) facing the podium (west)
    prop('press_riser', 18.0, -4.0, -90.0, 'Press')
    prop('pa_tower', 15.0, -7.5, -60.0, 'Press'); prop('pa_tower', 15.0, 12.0, -120.0, 'Press')
    # bandstand (14, 30): round timber platform, 8 cast-iron posts, green steel cone roof
    bx, by = T.M2['bandstand']
    oriented(CYL, (bx, by, 0.5), unreal.Rotator(0, 0, 0), (7.0, 7.0, 1.0), 'MI_Town_Stone_Limestone', 'Town_Bandstand_Base_stone', 'Bandstand')
    oriented(CYL, (bx, by, 1.02), unreal.Rotator(0, 0, 0), (6.6, 6.6, 0.04), 'MI_Town_Wood_Panel', 'Town_Bandstand_Floor_wood', 'Bandstand')
    for k in range(8):
        a = math.radians(22.5 + 45 * k)
        oriented(CYL, (bx + 3.1 * math.cos(a), by + 3.1 * math.sin(a), 1.0 + 1.6), unreal.Rotator(0, 0, 0), (0.14, 0.14, 3.2),
                 'MI_Town_Steel_Green', 'Town_Bandstand_Post%d_steel' % k, 'Bandstand')
    oriented(CONE, (bx, by, 4.2 + 1.1), unreal.Rotator(0, 0, 0), (7.6, 7.6, 2.2), 'MI_Town_Steel_Green', 'Town_Bandstand_Roof_steel', 'Bandstand')
    for k in range(4):
        prop('bench', bx + 6.0 * math.cos(math.radians(200 + 30 * k)), by + 6.0 * math.sin(math.radians(200 + 30 * k)),
             math.degrees(math.radians(200 + 30 * k)) + 90 + 180, 'Bandstand')
    # magnetometer tents at the square entrances: avenue mouth (64, 14) and Lime Walk (29, 44)
    for (mx, my), ax in ((T.M2['magnetometers'][0], 0.0), (T.M2['magnetometers'][1], 90.0)):
        prop('event_tent', mx, my, ax, 'Magnetometers', check=False)
        prop('magnetometer', mx, my, ax, 'Magnetometers', check=False)
        ux, uy = math.cos(math.radians(ax)), math.sin(math.radians(ax))
        px, py = -uy, ux
        prop('screening_table', mx - ux * 0.2 + px * 1.6, my - uy * 0.2 + py * 1.6, ax + 90, 'Magnetometers', check=False)
        for s in (-1, 1):
            for k in range(3):     # bike-rack funnel either side of the arch, outside the tent
                prop('barrier_bikerack', mx + ux * (2.8 + 2.6 * k) * 1 + px * s * 1.5, my + uy * (2.8 + 2.6 * k) + py * s * 1.5,
                     ax, 'Barriers', check=False)
                prop('barrier_bikerack', mx - ux * (2.8 + 2.6 * k) + px * s * 1.5, my - uy * (2.8 + 2.6 * k) + py * s * 1.5,
                     ax, 'Barriers', check=False)
    # bike-rack line closing the speech area to the south-east (behind the press riser), and along Bell Lane's north
    # kerb keeping the motorcade lane clear
    for k in range(5):
        prop('barrier_bikerack', 24.0, -6.0 + 2.6 * k, 90.0, 'Barriers')
    for k in range(6):
        prop('barrier_bikerack', -36.0 + 2.6 * k, -8.6, 0.0, 'Barriers')
    # motorcade in Bell Lane (m2 evac ends at (-8, -14); SUV1 is the destination)
    prop('car_suv', T.M2['suv1'][0], T.M2['suv1'][1], 180.0, 'Motorcade', check=False)
    prop('car_suv', T.M2['suv2'][0], T.M2['suv2'][1], 180.0, 'Motorcade')
    prop('van_police', T.M2['police_van'][0], T.M2['police_van'][1], 180.0, 'Motorcade')
    # bunting: 8 strings fanning out from the obelisk (z 8.5) to the arcade fronts (z 7), sag 1.6 m
    mx, my = T.MEMORIAL
    cols = ['MI_Town_Fabric_Red', 'MI_Town_Fabric_White', 'MI_Town_Fabric_Ochre', 'MI_Town_Fabric_Blue']
    ends = [(6.0, -20.2), (22.0, -20.2), (46.0, -20.2), (63.8, -10.0), (63.8, 38.0), (48.0, 43.8), (14.0, 43.8), (-3.8, 26.0)]
    for k, (ex, ey) in enumerate(ends):
        bunting('Town_Bunting_%d' % k, (mx, my, 8.6), (ex, ey, 7.0), 1.6, cols[k % 2:] + cols[:k % 2], 'Bunting')
    # strings across the avenue mouth between the corner houses and along the stall row
    bunting('Town_Bunting_avenue', (64.2, -0.6, 7.5), (64.2, 28.6, 7.5), 1.2, cols, 'Bunting')
    bunting('Town_Bunting_stalls', (8.0, -17.6, 4.6), (52.0, -17.6, 4.6), 0.4, cols, 'Bunting')
    # fair posters: advertising column (4 faces) + town-hall arcade piers + Lime Walk tent
    ax, ay = T.AD_COLUMN
    for k in range(4):
        a = math.radians(45 + 90 * k)
        poster('MI_Town_Paper_FairPoster', (ax + 0.67 * math.cos(a), ay + 0.67 * math.sin(a), 2.0), (math.cos(a), math.sin(a)),
               0.62, 0.88, 'Town_FairPoster_Column%d_paper' % k, 'Posters')
    for k, y in enumerate((-3.6, 10.0, 23.6)):
        poster('MI_Town_Paper_FairPoster', (-4.0, y, 1.9), (1.0, 0.0), 0.5, 0.71, 'Town_FairPoster_TownHall%d_paper' % k, 'Posters')
    K.save_level('Town_Dress_fair')
    L('TOWND fair placed %d skipped %s' % (STATE['placed'], STATE['skipped']))


# ==================================================================================================== CURFEW (m6)
def build_curfew():
    STATE.update(mission='m6', folder='Town/Dress/Curfew', placed=0, skipped=[])
    w = K.open_level('Town_Dress_curfew')
    K.clear(only_tag=False)
    kit.clear_folder('Town')
    blue = glow_mi('MI_Town_Glow_ISDBlue', (0.25, 0.45, 1.0), 80.0)
    red = glow_mi('MI_Town_Glow_ISDRed', (1.0, 0.08, 0.05), 60.0)
    white = glow_mi('MI_Town_Glow_LEDPanel', (1.0, 0.97, 0.92), 25.0)
    # ISD vans (kept positions; van 2 sits 0.4 m south of the mission's (106, 28) to clear the north facade)
    for k, (vx, vy) in enumerate(T.M6['isd_vans']):
        prop('van_isd', vx, vy, 180.0, 'ISD', check=False)
        z = K.gz(vx, vy) + 2.72
        box(vx - 0.6, vx, vy - 0.6, vy + 0.6, z, z + 0.14, blue, 'Town_ISDVan%d_LightBarBlue_lamp' % k, 'ISD', 'NoCollision', False)
        box(vx, vx + 0.6, vy - 0.6, vy + 0.6, z, z + 0.14, red, 'Town_ISDVan%d_LightBarRed_lamp' % k, 'ISD', 'NoCollision', False)
        point_light(vx, vy, z + 0.6, 2500.0, (0.35, 0.5, 1.0), 16.0, 'Town_ISDVan%d_LightBar' % k, 'ISD')
    # ANN satellite truck in the Bell Lane mouth (-1, -13), heading west; work light on the mast over the cab
    sx, sy = T.M6['sat_truck']
    prop('sat_truck', sx, sy, 180.0, 'Broadcast', check=False)
    spot_light(sx + 1.5, sy + 1.4, 5.0, (sx + 3.0, sy + 6.0, 0.0), 6000.0, 5600.0, 22.0, 55.0, 'Town_SatTruck_WorkLight', 'Broadcast')
    # cables from the truck to the town hall door
    for k in range(6):
        box(-3.2 + 0.0, -3.0, sy + 1.3 + k * 1.7, sy + 3.0 + k * 1.7, 0.0, 0.05, 'MI_Town_Steel_Dark', 'Town_BroadcastCable%d_cable' % k,
            'Broadcast', 'NoCollision', False)
    # delivery van (60, 1) along the east row: Cardinal's cover for (64, 4) / (70, 6)
    dx, dy = T.M6['delivery_van']
    prop('van', dx, dy, 90.0, 'Vehicles', check=False)
    # broadcast camera + LED panels in the council chamber (floor top z 4.9); Varga at (-6, 14) faces the camera
    z0 = 0.3 + 4.6
    for k, (ox, oy) in enumerate(((0.35, 0.0), (-0.2, 0.3), (-0.2, -0.3))):
        box(-10.5 + ox - 0.02, -10.5 + ox + 0.02, 14.0 + oy - 0.02, 14.0 + oy + 0.02, z0, z0 + 1.45, 'MI_Town_Steel_Dark',
            'Town_Camera_TripodLeg%d_steel' % k, 'Broadcast', 'NoCollision')
    box(-10.8, -10.1, 13.85, 14.15, z0 + 1.45, z0 + 1.75, 'MI_Town_Steel_Dark', 'Town_Camera_Body_steel', 'Broadcast')
    for k, y in enumerate((12.3, 15.7)):
        box(-9.62, -9.58, y - 0.02, y + 0.02, z0, z0 + 1.7, 'MI_Town_Steel_Dark', 'Town_LEDPanel%d_Stand_steel' % k, 'Broadcast', 'NoCollision')
        oriented(CUBE, (-9.55, y, z0 + 2.0), unreal.MathLibrary.make_rot_from_x(V3(1.0, (14.0 - y) * 0.6, 0.0)), (0.05, 0.6, 0.45),
                 white, 'Town_LEDPanel%d_lamp' % k, 'Broadcast', 'NoCollision', False)
    # shop shutters down: every ground-floor shopfront bay on the square, the lanes and the avenue
    sh = shopfronts(('sq_south', 'sq_north_w', 'sq_north_e', 'sq_east_s', 'sq_east_n', 'bell_south', 'council_north',
                     'av_south', 'av_north_w', 'av_north_e', 'mill_w', 'mill_e'))
    for k, (x0, x1, y0, y1, z0_, z1_, lab) in enumerate(sh):
        box(x0, x1, y0, y1, z0_, z1_, 'MI_Town_Steel_Shutter', 'Town_Shutter_%03d_steel' % k, 'Shutters')
    # curfew notices: advertising column, town-hall arcade piers, lamp posts round the square, avenue facades
    ax, ay = T.AD_COLUMN
    for k in range(4):
        a = math.radians(90 * k)
        poster('MI_Town_Paper_CurfewNotice', (ax + 0.67 * math.cos(a), ay + 0.67 * math.sin(a), 1.9), (math.cos(a), math.sin(a)),
               0.5, 0.71, 'Town_CurfewNotice_Column%d_paper' % k, 'Notices')
    for k, y in enumerate((-3.6, 5.2, 14.0, 22.8, 31.6)):
        poster('MI_Town_Paper_CurfewNotice', (-4.0, y, 1.8 + 0.3), (1.0, 0.0), 0.42, 0.6, 'Town_CurfewNotice_TownHall%d_paper' % k, 'Notices')
    r = random.Random(6)
    nn = 0
    for b in B:
        if b['seg'] not in ('av_south', 'av_north_w', 'av_north_e', 'bell_south', 'sq_south', 'sq_north_w', 'sq_north_e'):
            continue
        if r.random() < 0.45:
            continue
        sp = b['spec']
        u = r.uniform(0.6, b['width'] - 0.6)
        p = KL.to_world(sp['origin'], sp['yaw'], (u, 0.0, 0.0))
        f = b['front_normal']
        poster('MI_Town_Paper_CurfewNotice', (p[0], p[1], r.uniform(1.5, 1.9)), (f[0], f[1]), 0.42, 0.6,
               'Town_CurfewNotice_%s_paper' % b['label'], 'Notices')
        nn += 1
    # leftover fair bunting: three tired strings (one torn, hanging low at its far end)
    mx, my = T.MEMORIAL
    cols = ['MI_Town_Fabric_Red', 'MI_Town_Fabric_White', 'MI_Town_Fabric_Ochre', 'MI_Town_Fabric_Blue']
    bunting('Town_Bunting_left0', (mx, my, 8.6), (22.0, -20.2, 7.0), 2.0, cols, 'Bunting')
    bunting('Town_Bunting_left1', (mx, my, 8.6), (63.8, 38.0, 7.0), 1.9, cols[1:] + cols[:1], 'Bunting', droop=3.2)
    bunting('Town_Bunting_left2', (64.2, -0.6, 7.5), (64.2, 28.6, 7.5), 1.6, cols, 'Bunting')
    K.save_level('Town_Dress_curfew')
    L('TOWND curfew placed %d shutters %d notices %d skipped %s' % (STATE['placed'], len(sh), nn, STATE['skipped']))


build_fair()
build_curfew()
L('TOWND_DONE')
