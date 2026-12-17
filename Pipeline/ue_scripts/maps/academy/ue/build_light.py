# W14 ACADEMY (ue-py): the three lighting presets, each a self-contained sublevel (adapted from TOWN's build_light.py).
#   Academy_Light_morning  m1 07:30: sun bearing 120 / elevation 8, ground mist (dense low height fog + volumetric), long shadows
#   Academy_Light_midday   m3 11:00: sun 160 / 40, clear with light haze (aerial perspective for the 500-1000 m hillside)
#   Academy_Light_dusk     m5: sun 250 / -4 (twilight sky), 4 pad floodlight masts x 3 LED heads (1 shadowed per mast = 4),
#                          armoury canopy + security + fuel canopy practicals (unshadowed, BR_Practical), lit office windows
# Every look value lives in cfg/light_cfg.json (re-run to apply). Assets: /Game/BRMaps/Academy/Lighting/*.
import json, math, sys, unreal
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/maps/academy/ue')
import acalib as K
import layout as LY
from acalib import L, V, R, eal, eas
AT = unreal.AssetToolsHelpers.get_asset_tools()
MEL = unreal.MaterialEditingLibrary
CFG = json.load(open(K.HERE + '/cfg/light_cfg.json'))
LDIR = K.ASSETS + '/Lighting'
PRESETS = CFG.get('_build', ['morning', 'midday', 'dusk'])
try:
    _A = json.load(open(K.DATA + '/light_args.json'))
    PRESETS = _A.get('presets', PRESETS)
except Exception:
    pass


def lc(c):
    return unreal.LinearColor(*(list(c) + [1.0] * (4 - len(c))))


# ------------------------------------------------------------------------------------------- materials
def glow_material():
    path = LDIR + '/M_ACA_Glow'
    if eal.does_asset_exist(path):
        return unreal.load_asset(path)
    m = AT.create_asset('M_ACA_Glow', LDIR, unreal.Material, unreal.MaterialFactoryNew())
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
        L('ACAL no engine cloud material'); return None
    mi = unreal.load_asset(path) if eal.does_asset_exist(path) else \
        AT.create_asset(name, LDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    for p in ('Cloud_GlobalCoverage', 'Cloud_GlobalDensity'):
        L('ACAL cloud parent default %s = %s' % (p, MEL.get_material_instance_scalar_parameter_value(parent, p)))
    vals = []
    for p, v in (('Cloud_GlobalCoverage', coverage), ('Cloud_GlobalDensity', density)):
        ok = MEL.set_material_instance_scalar_parameter_value(mi, p, v)
        if not ok:      # (TOWN's fix) the parent is itself an MI: write the override list directly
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
        L('ACAL cloud %s %s now %s' % (name, p, MEL.get_material_instance_scalar_parameter_value(mi, p)))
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
        if isinstance(v, dict):
            setp(cur, v)
            obj.set_editor_property(k, cur)
            continue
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
    cm_ = cloud_mi('MI_ACA_Cloud_' + c['name'], c['cloud']['coverage'], c['cloud']['density'])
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
    K.open_level('Academy_Light_' + c['name'])
    K.clear(only_tag=False)
    base_env(c)


def build_dusk(c):
    K.open_level('Academy_Light_dusk')
    K.clear(only_tag=False)
    base_env(c)
    n = c['night']
    mi_fl = glow_mi('MI_ACA_Glow_Flood', n['flood_glow'], n['flood_glow_intensity'])
    pad_c = ((LY.PAD['x0'] + LY.PAD['x1']) * 0.5, (LY.PAD['y0'] + LY.PAD['y1']) * 0.5)
    nl = 0
    for i, (mx, my) in enumerate(LY.FLOODLIGHTS):
        gz = K.gz(mx, my)
        hz = gz + n['flood_head_z']
        # aim: the three heads fan over the pad quarter in front of the mast (middle head shadowed)
        tx0, ty0 = pad_c
        side = 1.0 if my < pad_c[1] else -1.0
        targets = [(tx0 - 28.0 if mx < pad_c[0] else tx0 + 28.0, my + side * 26.0),
                   (tx0 - 5.0 if mx < pad_c[0] else tx0 + 5.0, my + side * 36.0),
                   (mx + (35.0 if mx < pad_c[0] else -35.0), my + side * 14.0)]
        for j, (tx, ty) in enumerate(targets):
            p = dict(n['flood']); p['cast_shadows'] = (j == 0)
            hx = mx + 0.35 * (tx - mx) / max(1.0, math.hypot(tx - mx, ty - my))
            hy = my + 0.35 * (ty - my) / max(1.0, math.hypot(tx - mx, ty - my))
            spot(hx, hy, hz, aim((hx, hy, hz), (tx, ty, K.gz(tx, ty))), p, 'Flood_%d_%d' % (i, j), 'Lighting/Floodlights')
            glow(SPHERE, hx, hy, hz - 0.12, [0.35, 0.35, 0.18], mi_fl, 'FloodGlow_%d_%d' % (i, j), 'Lighting/Glow')
            nl += 1
    # armoury entrance canopy (P5) + security spots on the armoury facade corners + fuel canopy
    point(0.0, -220.0, K.gz(0.0, -220.0) + LY.CANOPY['h'] - 0.25, n['canopy'], 'Canopy_P5', 'Lighting/Practicals')
    for (sx, sy) in ((-1.7, -236.0), (-1.7, -206.8)):
        src = (sx, sy, K.gz(sx, sy) + 3.9)
        spot(src[0], src[1], src[2], aim(src, (sx + 9.0, sy, 0.0)), n['security'], 'Security_%d' % nl, 'Lighting/Practicals')
        nl += 1
    fx, fy = LY.FUEL['c']
    point(fx, fy, K.gz(fx, fy) + 4.2, n['canopy'], 'FuelCanopy', 'Lighting/Practicals')
    L('ACAL dusk lights=%d (+2 points)' % nl)


for name in PRESETS:
    c = CFG[name]; c['name'] = name
    (build_dusk if name == 'dusk' else build_day)(c)
    K.save_level('Academy_Light_' + name)
L('ACAL_DONE')
