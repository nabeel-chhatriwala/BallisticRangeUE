# W14 TOWN step (ue-py): the two lighting presets, each a self-contained sublevel.
#   Town_Light_day   m2 10:30 bright autumn: sun bearing 230 / elevation 30 (post frame), scattered cumulus, crisp shadows
#   Town_Light_night m6 22:30: moon bearing 40 / elevation 25, broken cloud, sodium lanterns (unshadowed, BR_Practical),
#                    4 memorial ground spots (2 shadowed), lit council chamber, thin avenue fog (volumetric), wet ground
#                    (the landscape material turns wet by itself when the atmosphere light is moon-dim)
# Every look value lives in light_cfg.json (re-run to apply). Assets: /Game/BRMaps/Town/Lighting/*.
import json, math, sys, unreal
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/town')
import townlib as K
from townlib import T, L, V, R, eal, eas
AT = unreal.AssetToolsHelpers.get_asset_tools()
MEL = unreal.MaterialEditingLibrary
CFG = json.load(open(K.HERE + '/light_cfg.json'))
LDIR = K.ASSETS + '/Lighting'
PRESETS = CFG.get('_build', ['day', 'night'])


def lc(c):
    return unreal.LinearColor(*(list(c) + [1.0] * (4 - len(c))))


# ------------------------------------------------------------------------------------------- materials
def glow_material():
    path = LDIR + '/M_Town_Glow'
    if eal.does_asset_exist(path):
        return unreal.load_asset(path)
    m = AT.create_asset('M_Town_Glow', LDIR, unreal.Material, unreal.MaterialFactoryNew())
    m.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_UNLIT)
    m.set_editor_property('used_with_nanite', True)
    m.set_editor_property('used_with_instanced_static_meshes', True)
    col = MEL.create_material_expression(m, unreal.MaterialExpressionVectorParameter, -600, 0)
    col.set_editor_property('parameter_name', 'Color'); col.set_editor_property('default_value', unreal.LinearColor(1.0, 0.55, 0.18, 1))
    it = MEL.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -600, 200)
    it.set_editor_property('parameter_name', 'Intensity'); it.set_editor_property('default_value', 30.0)
    mul = MEL.create_material_expression(m, unreal.MaterialExpressionMultiply, -300, 100)
    MEL.connect_material_expressions(col, '', mul, 'A'); MEL.connect_material_expressions(it, '', mul, 'B')
    MEL.connect_material_property(mul, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    MEL.recompile_material(m)
    K.save_asset(m)
    return m


def glow_mi(name, color, intensity):
    path = LDIR + '/' + name
    mi = unreal.load_asset(path) if eal.does_asset_exist(path) else \
        AT.create_asset(name, LDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, glow_material())
    MEL.set_material_instance_vector_parameter_value(mi, 'Color', lc(color))
    MEL.set_material_instance_scalar_parameter_value(mi, 'Intensity', intensity)
    K.save_asset(mi)
    return mi


def cloud_mi(name, coverage, density):
    path = LDIR + '/' + name
    parent = unreal.load_asset('/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst')
    if not parent:
        L('TOWNL no engine cloud material'); return None
    mi = unreal.load_asset(path) if eal.does_asset_exist(path) else \
        AT.create_asset(name, LDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    vals = []
    for p, v in (('Cloud_GlobalCoverage', coverage), ('Cloud_GlobalDensity', density)):
        ok = MEL.set_material_instance_scalar_parameter_value(mi, p, v)
        if not ok:      # fallback: write the override list directly
            pi = unreal.MaterialParameterInfo()
            pi.set_editor_property('name', p)
            pi.set_editor_property('association', unreal.MaterialParameterAssociation.GLOBAL_PARAMETER)
            pi.set_editor_property('index', -1)
            sv = unreal.ScalarParameterValue()
            sv.set_editor_property('parameter_info', pi); sv.set_editor_property('parameter_value', v)
            vals.append(sv)
    if vals:
        cur = [x for x in mi.get_editor_property('scalar_parameter_values')
               if str(x.get_editor_property('parameter_info').get_editor_property('name')) not in ('Cloud_GlobalCoverage', 'Cloud_GlobalDensity')]
        mi.set_editor_property('scalar_parameter_values', cur + vals)
        MEL.update_material_instance(mi)
    for p in ('Cloud_GlobalCoverage', 'Cloud_GlobalDensity'):
        L('TOWNL cloud %s %s now %s' % (name, p, MEL.get_material_instance_scalar_parameter_value(mi, p)))
    K.save_asset(mi)
    return mi


# ------------------------------------------------------------------------------------------- actors
def spawn(cls, x, y, z, rot=(0, 0, 0), label='', folder='Lighting'):
    a = eas.spawn_actor_from_class(cls, K.cm(x, y, z), R(*rot))
    return K.tagged(a, label, folder)


def setp(obj, d):
    for k, v in d.items():
        if k.startswith('_'):
            continue
        cur = obj.get_editor_property(k)
        if isinstance(cur, unreal.LinearColor):
            v = lc(v)
        elif isinstance(cur, unreal.Color):
            v = unreal.Color(*[int(c) for c in v]) if len(v) == 4 else unreal.Color(int(v[0]), int(v[1]), int(v[2]), 255)
        elif isinstance(cur, unreal.Vector):
            v = V(*v)
        elif hasattr(cur, '__class__') and isinstance(v, str) and '.' in v:
            mod, enum = v.split('.', 1)
            v = getattr(getattr(unreal, mod), enum)
        obj.set_editor_property(k, v)


def sun_rot(bearing, elev):
    """Rotator of a directional light whose SOURCE is at (bearing, elevation) in the post frame."""
    return (0.0, -elev, bearing + 180.0)


def base_env(c):
    s = c['sun']
    sun = spawn(unreal.DirectionalLight, 0, 0, 60, sun_rot(s['bearing'], s['elevation']), c['sun_label'])
    sc = sun.light_component
    sc.set_mobility(unreal.ComponentMobility.MOVABLE)
    sc.set_editor_property('atmosphere_sun_light', True)
    setp(sc, s['props'])
    atmo = spawn(unreal.SkyAtmosphere, 0, 0, 0, label='SkyAtmosphere')
    ac = atmo.get_component_by_class(unreal.SkyAtmosphereComponent)
    ac.set_editor_property('transform_mode', unreal.SkyAtmosphereTransformMode.PLANET_TOP_AT_ABSOLUTE_WORLD_ORIGIN)
    setp(ac, c['atmo'])
    sky = spawn(unreal.SkyLight, 0, 0, 20, label='SkyLight')
    skc = sky.light_component
    skc.set_mobility(unreal.ComponentMobility.MOVABLE)
    skc.set_editor_property('real_time_capture', True)
    skc.set_editor_property('source_type', unreal.SkyLightSourceType.SLS_CAPTURED_SCENE)
    setp(skc, c['skylight'])
    cloud = spawn(unreal.VolumetricCloud, 0, 0, 0, label='VolumetricCloud')
    cc = cloud.get_component_by_class(unreal.VolumetricCloudComponent)
    cm_ = cloud_mi('MI_Town_Cloud_' + c['name'], c['cloud']['coverage'], c['cloud']['density'])
    if cm_:
        cc.set_editor_property('material', cm_)
    setp(cc, c['cloud'].get('props', {}))
    fog = spawn(unreal.ExponentialHeightFog, 0, 0, c['fog'].get('_z', 0.0), label='HeightFog')
    setp(fog.component, c['fog'])
    ppv = spawn(unreal.PostProcessVolume, 0, 0, 0, label='PostProcess_' + c['name'])
    ppv.set_editor_property('unbound', True)
    ppv.set_editor_property('priority', 0.0)
    st = ppv.get_editor_property('settings')
    for k, v in c['post'].items():
        cur = st.get_editor_property(k)
        if isinstance(cur, unreal.Vector4):
            v = unreal.Vector4(*v)
        elif isinstance(cur, unreal.LinearColor):
            v = lc(v)
        elif isinstance(v, str) and v.startswith('/'):
            v = unreal.load_asset(v)
        elif isinstance(v, str):
            mod, enum = v.split('.', 1); v = getattr(getattr(unreal, mod), enum)
        st.set_editor_property('override_' + k, True)
        st.set_editor_property(k, v)
    ppv.set_editor_property('settings', st)
    return sun


def point(x, y, z, p, label, folder, practical=True):
    a = spawn(unreal.PointLight, x, y, z, label=label, folder=folder)
    c = a.point_light_component
    c.set_mobility(unreal.ComponentMobility.MOVABLE)
    c.set_editor_property('intensity_units', unreal.LightUnits.LUMENS)
    c.set_editor_property('use_temperature', True)
    setp(c, p)
    if practical:
        a.tags = list(a.tags) + ['BR_Practical']
    return a


def spot(x, y, z, rot, p, label, folder, practical=True):
    a = spawn(unreal.SpotLight, x, y, z, rot, label=label, folder=folder)
    c = a.spot_light_component
    c.set_mobility(unreal.ComponentMobility.MOVABLE)
    c.set_editor_property('intensity_units', unreal.LightUnits.LUMENS)
    c.set_editor_property('use_temperature', True)
    setp(c, p)
    if practical:
        a.tags = list(a.tags) + ['BR_Practical']
    return a


def rect(x, y, z, rot, p, label, folder):
    a = spawn(unreal.RectLight, x, y, z, rot, label=label, folder=folder)
    c = a.rect_light_component
    c.set_mobility(unreal.ComponentMobility.MOVABLE)
    c.set_editor_property('intensity_units', unreal.LightUnits.LUMENS)
    c.set_editor_property('use_temperature', True)
    setp(c, p)
    a.tags = list(a.tags) + ['BR_Practical']
    return a


def aim(frm, to):
    d = (to[0] - frm[0], to[1] - frm[1], to[2] - frm[2])
    yaw = math.degrees(math.atan2(d[1], d[0])); pitch = math.degrees(math.atan2(d[2], math.hypot(d[0], d[1])))
    return (0.0, pitch, yaw)


SPHERE = '/Engine/BasicShapes/Sphere'
PLANE = '/Engine/BasicShapes/Plane'
CYL = '/Engine/BasicShapes/Cylinder'


def glow(mesh, x, y, z, scale, mi, label, folder, rot=(0, 0, 0)):
    a = K.spawn_mesh(mesh, x, y, z, rot[2], label, folder, scale, [mi], collision='NoCollision', pitch=rot[1], roll=rot[0], cast_shadow=False)
    a.static_mesh_component.set_editor_property('affect_distance_field_lighting', False)
    return a


# ------------------------------------------------------------------------------------------- presets
def build_day(c):
    K.open_level('Town_Light_day')
    K.clear(only_tag=False)
    base_env(c)


def build_night(c):
    K.open_level('Town_Light_night')
    K.clear(only_tag=False)
    base_env(c)
    n = c['night']
    mi_sod = glow_mi('MI_Town_Glow_Sodium', n['sodium_glow'], n['sodium_glow_intensity'])
    nl = 0
    for kind, x, y, yaw in T.lamp_spots():
        z = K.gz(x, y) + T.LAMP_Z[kind]
        lx, ly = x, y
        if kind == 'avenue':      # lamp head on an arm 1.2 m toward the road
            lx += 1.2 * math.cos(math.radians(yaw)); ly += 1.2 * math.sin(math.radians(yaw))
        p = dict(n['lamp_' + kind])
        point(lx, ly, z - 0.15, p, 'Lamp_%s_%d' % (kind, nl), 'Lighting/Lamps')
        glow(SPHERE, lx, ly, z - 0.15 - 0.5 * n['glow_size'][kind], [n['glow_size'][kind]] * 3, mi_sod,
             'Glow_%s_%d' % (kind, nl), 'Lighting/Glow')
        nl += 1
    # memorial: 4 ground spots at the plinth corners aiming at the obelisk (2 shadowed)
    mx, my = T.MEMORIAL
    for i, (dx, dy) in enumerate(((-3.4, -3.4), (3.4, -3.4), (3.4, 3.4), (-3.4, 3.4))):
        p = dict(n['memorial_spot']); p['cast_shadows'] = i in n['memorial_shadowed']
        src = (mx + dx, my + dy, K.gz(mx + dx, my + dy) + 0.25)
        spot(src[0], src[1], src[2], aim(src, (mx, my, 6.0)), p, 'MemorialSpot_%d' % i, 'Lighting/Memorial')
    # council chamber (town hall first floor behind the balcony, m6 broadcast room): warm interior light out of the window
    cx, cy, cz = n['council']['pos']
    rect(cx, cy, cz, aim((cx, cy, cz), (-14.0, cy, cz - 1.6)), n['council']['rect'], 'CouncilChamber_Rect', 'Lighting/TownHall')
    point(cx - 3.0, cy, cz + 0.6, n['council']['fill'], 'CouncilChamber_Fill', 'Lighting/TownHall')
    # lit clock dials (town-hall tower x4, station): a thin glow disc just proud of each face, under the hands
    mi_clk = glow_mi('MI_Town_Glow_ClockFace', n['clock_glow'], n['clock_glow_intensity'])
    tx, ty = T.CLOCK_TOWER[0], T.CLOCK_TOWER[1]
    dials = [((tx + nx * 2.6, ty + ny * 2.6, 28.3), (nx, ny), 3.0) for nx, ny in ((1, 0), (-1, 0), (0, 1), (0, -1))]
    dials.append(((229.7, 14.0, 11.6), (-1.0, 0.0), 2.4))
    for k, ((x, y, z), (nx, ny), dia) in enumerate(dials):
        rr = unreal.MathLibrary.make_rot_from_z(V(nx, ny, 0.0))
        g = glow(CYL, x + nx * 0.088, y + ny * 0.088, z, [dia - 0.06, dia - 0.06, 0.01], mi_clk, 'Glow_ClockDial_%d' % k, 'Lighting/Clocks')
        g.set_actor_rotation(rr, False)
    # lit windows: warm interior cards 0.4 m behind ~30 % of the street-facing upper windows (seeded); hidden inside the
    # KIT blockout boxes, visible through the real window modules once KIT publishes them
    import random
    sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/kit')
    import kit_layout as KL
    r = random.Random(22)
    warm = glow_mi('MI_Town_Glow_WindowWarm', n['window_warm'], n['window_intensity'])
    cool = glow_mi('MI_Town_Glow_WindowCool', n['window_cool'], n['window_intensity'] * 0.5)
    B = json.load(open(K.DATA + '/buildings.json'))['buildings']
    nw = 0
    for b in B:
        if b['seg'] in ('massing', 'civic'):
            continue
        sp = b['spec']
        _, pieces = KL.layout(sp, warn=lambda m: None)
        f = b['front_normal']
        for p in pieces:
            if p.get('facade') != 'front' or p.get('kind') != 'window' or r.random() > n['window_share']:
                continue
            o = p['o']; sx, sy, sz = p['size']
            c = KL.to_world(sp['origin'], sp['yaw'], (o[0] + sx / 2, o[1] + sy + 0.4, o[2] + sz * 0.5))
            tang = (-f[1], f[0], 0.0)
            rot = unreal.MathLibrary.make_rot_from_zx(V(f[0], f[1], 0.0), V(*tang))   # card normal = facade outward normal
            g = glow(PLANE, c[0], c[1], c[2], [sx * 0.012 * 60, sz * 0.012 * 55, 1.0], warm if r.random() > 0.15 else cool,
                     'Glow_Window_%d' % nw, 'Lighting/Windows')
            g.set_actor_rotation(rot, False)
            nw += 1
    L('TOWNL night lamps=%d windows=%d' % (nl, nw))


for name in PRESETS:
    c = CFG[name]; c['name'] = name
    (build_day if name == 'day' else build_night)(c)
    K.save_level('Town_Light_' + name)
L('TOWNL_DONE')
