# Look-dev stills of /Game/Maps/Range_Main with trial lighting/post parameters (NOT saved).
#   ue-py-gpu look.py      config: ue_scripts/polish/look_cfg.json
#   {"params": "look_params.json" | {...}, "extra": {...}, "shots": [...], "tods": [19.0], "res": [1280, 720],
#    "frames": 48, "tag": "x", "cvars": ["r.X 1", ...], "chart": true}
import json, math, os, sys, unreal
HERE = 'C:/Users/confido_employee/ue_scripts/polish'
sys.path.insert(0, HERE)
import polish_lib as P
OUT = 'C:/Users/confido_employee/ue_shots/render2'
L = unreal.log
lib = unreal.RangeTerrainEditorLibrary
V = unreal.Vector
R2 = 'C:/Users/confido_employee/ue_scripts/render2'
cfg = json.load(open(R2 + '/' + (os.environ.get('R2CFG') or 'look_cfg.json')))
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)

unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
L('POLISH levels %s' % [l.get_path_name() for l in unreal.EditorLevelUtils.get_levels(world)])
for c in ['r.TextureStreaming 0'] + cfg.get('cvars', []):
    unreal.SystemLibrary.execute_console_command(world, c)

params = cfg.get('params', {})
if isinstance(params, str):
    params = json.load(open(HERE + '/' + params))
params = dict(params)
for k, v in cfg.get('extra', {}).items():
    params.setdefault(k, {})
    params[k] = dict(params[k]); params[k].update(v)
P.apply_params(world, params)
sun = P.find_actor(world, 'Sun')

# ------------------------------------------------------------------ calibration chart (tests/range_view.gd "chart")
CARD_MAT = '/Game/Range/Lighting/Debug/M_BR_CalibCard'


def card_material():
    if unreal.EditorAssetLibrary.does_asset_exist(CARD_MAT):
        return unreal.load_asset(CARD_MAT)
    mel = unreal.MaterialEditingLibrary
    at = unreal.AssetToolsHelpers.get_asset_tools()
    m = at.create_asset('M_BR_CalibCard', '/Game/Range/Lighting/Debug', unreal.Material, unreal.MaterialFactoryNew())
    bc = mel.create_material_expression(m, unreal.MaterialExpressionVectorParameter, -400, 0)
    bc.set_editor_property('parameter_name', 'BaseColor')
    rg = mel.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -400, 200)
    rg.set_editor_property('parameter_name', 'Roughness'); rg.set_editor_property('default_value', 0.95)
    mt = mel.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -400, 300)
    mt.set_editor_property('parameter_name', 'Metallic'); mt.set_editor_property('default_value', 0.0)
    mel.connect_material_property(bc, '', unreal.MaterialProperty.MP_BASE_COLOR)
    mel.connect_material_property(rg, '', unreal.MaterialProperty.MP_ROUGHNESS)
    mel.connect_material_property(mt, '', unreal.MaterialProperty.MP_METALLIC)
    mel.recompile_material(m)
    unreal.EditorAssetLibrary.save_loaded_asset(m)
    return m


def card_mi(name, rgb, rough=0.95, metal=0.0):
    p = '/Game/Range/Lighting/Debug/MI_BR_Calib_' + name
    if unreal.EditorAssetLibrary.does_asset_exist(p):
        return unreal.load_asset(p)
    at = unreal.AssetToolsHelpers.get_asset_tools()
    mi = at.create_asset('MI_BR_Calib_' + name, '/Game/Range/Lighting/Debug', unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    mel = unreal.MaterialEditingLibrary
    mi.set_editor_property('parent', card_material())
    mel.set_material_instance_vector_parameter_value(mi, 'BaseColor', unreal.LinearColor(rgb, rgb, rgb, 1))
    mel.set_material_instance_scalar_parameter_value(mi, 'Roughness', rough)
    mel.set_material_instance_scalar_parameter_value(mi, 'Metallic', metal)
    unreal.EditorAssetLibrary.save_loaded_asset(mi)
    return mi


def ground_z(xg, zg):
    hit = unreal.SystemLibrary.line_trace_single(world, P.g2u(xg, 200, zg), P.g2u(xg, -50, zg), unreal.TraceTypeQuery.TRACE_TYPE_QUERY1,
                                                 True, [], unreal.DrawDebugTrace.NONE, True)
    t = hit.to_tuple()
    return t[4].z / 100.0


def vnorm(a):
    l = math.sqrt(sum(x * x for x in a)); return tuple(x / l for x in a)


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


CARDS = []   # (label, godot world pos)
cube = unreal.load_asset('/Engine/BasicShapes/Cube')
sphere = unreal.load_asset('/Engine/BasicShapes/Sphere')


def build_chart(tod):
    sd = P.solar(tod)
    sh = vnorm((sd[0], 0.0, sd[2]))
    th = math.radians(40.0)
    to_cam = (sh[0] * math.cos(th) + sh[2] * math.sin(th), 0.0, -sh[0] * math.sin(th) + sh[2] * math.cos(th))
    c = [6.0, 0.0, -8.0]
    c[1] = ground_z(c[0], c[2]) + 1.1
    cp = (c[0] + to_cam[0] * 4.2, c[1] + 0.45, c[2] + to_cam[2] * 4.2)
    side = vnorm(cross(to_cam, (0, 1, 0)))
    n = vnorm(tuple(to_cam[i] + sd[i] for i in range(3)))
    mats = {'black': card_mi('Black', 0.03), 'grey': card_mi('Grey', 0.18), 'white': card_mi('White', 0.90)}
    spawned = []
    for label, sgn, shade in (('sun', -1, False), ('shade', 1, True)):
        cc = tuple(c[i] + sgn * side[i] * 0.75 for i in range(3))
        up = (0, 1, 0)
        xr = vnorm(cross(up, n))         # root +X (Basis.looking_at(-n): Z = n, X = up x Z)
        rot = unreal.MathLibrary.make_rot_from_x(P.gdir(*n))
        for i, (nm, refl) in enumerate((('black', 0.03), ('grey', 0.18), ('white', 0.90))):
            p = tuple(cc[k] + (i - 1) * 0.28 * xr[k] for k in range(3))
            a = eas.spawn_actor_from_class(unreal.StaticMeshActor, P.g2u(*p), rot)
            a.static_mesh_component.set_mobility(unreal.ComponentMobility.MOVABLE)
            a.static_mesh_component.set_static_mesh(cube)
            a.set_actor_scale3d(V(0.01, 0.24, 0.24))
            a.static_mesh_component.set_material(0, mats[nm])
            spawned.append(a)
            CARDS.append(('%s.%s' % (label, nm), p))
        if shade:
            sdv = sd
            bc = (cc[0] + sdv[0] * 1.3, cc[1] + 0.1 + sdv[1] * 1.3, cc[2] + sdv[2] * 1.3)
            b = eas.spawn_actor_from_class(unreal.StaticMeshActor, P.g2u(*bc), unreal.MathLibrary.make_rot_from_x(P.gdir(*sdv)))
            b.static_mesh_component.set_mobility(unreal.ComponentMobility.MOVABLE)
            b.static_mesh_component.set_static_mesh(cube)
            b.set_actor_scale3d(V(0.02, 1.6, 1.4))
            b.static_mesh_component.set_editor_property('cast_hidden_shadow', True)
            b.static_mesh_component.set_editor_property('affect_distance_field_lighting', False)
            b.static_mesh_component.set_visibility(False)
            spawned.append(b)
    return cp, tuple(c), 40.0


def project(eye, rot, hfov, W, H, pw):
    f = unreal.MathLibrary.get_forward_vector(rot); r = unreal.MathLibrary.get_right_vector(rot); u = unreal.MathLibrary.get_up_vector(rot)
    d = pw - eye
    x = d.dot(f); y = d.dot(r); z = d.dot(u)
    k = (W / 2) / math.tan(math.radians(hfov) / 2)
    return W / 2 + y / x * k, H / 2 - z / x * k, 24.0 / (x) * k   # px, py, card size (px)


# ---------------------------------------------------------------- RENDER2: practical lights + ABRTimeOfDay presets
def spawn_practicals(lights):
    for d in lights:
        a = eas.spawn_actor_from_class(unreal.SpotLight, V(*d['loc']), unreal.Rotator(0, -90, 0))
        a.tags = ['BR_Practical']
        c = a.get_component_by_class(unreal.SpotLightComponent)
        c.set_mobility(unreal.ComponentMobility.MOVABLE)
        c.set_editor_property('intensity_units', unreal.LightUnits.LUMENS)
        c.set_editor_property('intensity', d.get('lumens', 3000.0))
        c.set_editor_property('use_temperature', True)
        c.set_editor_property('temperature', d.get('temp', 2900.0))
        c.set_editor_property('outer_cone_angle', d.get('outer', 70.0))
        c.set_editor_property('inner_cone_angle', d.get('inner', 30.0))
        c.set_editor_property('attenuation_radius', d.get('atten', 900.0))
        c.set_editor_property('source_radius', d.get('source_radius', 12.0))
        c.set_editor_property('cast_shadows', d.get('shadows', True))
        c.set_editor_property('volumetric_scattering_intensity', d.get('volumetric', 0.5))


TOD = None
if cfg.get('practicals'):
    spawn_practicals(json.load(open(R2 + '/' + cfg['practicals'])) if isinstance(cfg['practicals'], str) else cfg['practicals'])
if hasattr(unreal, 'BRTimeOfDay') and any('tod' in v for v in cfg.get('variants', [])):
    TOD = eas.spawn_actor_from_class(unreal.BRTimeOfDay, V(0, 0, 600), unreal.Rotator(0, 0, 0))
    TOD.set_editor_property('look_dev', True)
    TOD.bind_targets()
    PRESETS = list(unreal.BRTimeOfDay.default_presets())
    if cfg.get('tod_presets'):
        PRESETS = []
        for d in json.load(open(R2 + '/' + cfg['tod_presets'])):
            p = unreal.BRTodPreset()
            for k, v in d.items():
                p.set_editor_property(k, P._conv(p.get_editor_property(k), v))
            PRESETS.append(p)


def apply_tod(name, over):
    p = [x for x in PRESETS if x.get_editor_property('name').lower().replace(' ', '') == str(name).lower().replace(' ', '')][0]
    p = p.copy() if hasattr(p, 'copy') else p
    for k, v in over.items():
        p.set_editor_property(k, P._conv(p.get_editor_property(k), v))
    TOD.apply_preset_values(p)
    L('R2 tod %s applied (%s)' % (name, over))
    return p.get_editor_property('hours')


W, H = cfg.get('res', [1280, 720])
FRAMES = int(cfg.get('frames', 48))
meas = {}
variants = cfg.get('variants', [{'tag': cfg.get('tag', 'x'), 'extra': {}}])
for var in variants:
    TAG = var['tag']
    vp = {k: dict(v) for k, v in params.items() if not k.startswith("_")}
    for k, v in var.get('extra', {}).items():
        vp.setdefault(k, {}); vp[k].update(v)
    P.apply_params(world, vp)
    for c in var.get('cvars', []):
        unreal.SystemLibrary.execute_console_command(world, c)
    tod_list = var.get('tods', cfg.get('tods', [19.0]))
    if 'tod' in var:
        tod_list = [apply_tod(var['tod'], var.get('tod_over', {}))]
        for k, v in var.get('extra_after', {}).items():
            P.apply_params(world, {k: v})
    for tod in tod_list:
        if not cfg.get('keep_sun', False) and 'tod' not in var:
            sun.set_actor_rotation(P.solar_rot(tod), False)
        for name in var.get('shots', cfg.get('shots', ['bench'])):
            if name == 'chart':
                if not CARDS:
                    eye_g, tgt_g, vfov = chart_cam = build_chart(tod)
                eye_g, tgt_g, vfov = chart_cam
            elif name == 'sun':
                sd = P.solar(tod)
                eye_g = (25.0, 1.7, -20.0); tgt_g = (25 + sd[0] * 100, 1.7 + sd[1] * 100 - 12, -20 + sd[2] * 100); vfov = 60.0
            else:
                eye_g, tgt_g, vfov = P.VIEWS[name]
            e = P.g2u(*eye_g); t = P.g2u(*tgt_g)
            rot = unreal.MathLibrary.make_rot_from_x(t - e)
            hfov = math.degrees(2 * math.atan(math.tan(math.radians(vfov) / 2) * W / H))
            path = '%s/%s_%s_t%s.png' % (OUT, TAG, name, ('%.2f' % tod).replace('.', 'p'))
            if 'capture_mode' in cfg:
                ok = unreal.BRLookDevLibrary.capture_view_ex(world, e, rot, hfov, W, H, FRAMES, path, int(var.get('capture_mode', cfg['capture_mode'])))
            else:
                ok = lib.capture_view(world, e, rot, hfov, W, H, FRAMES, path)
            L('POLISH shot %s ok=%s' % (path, ok))
            if name == 'chart':
                meas.setdefault(TAG, {})[path] = [(lb,) + project(e, rot, hfov, W, H, P.g2u(*p)) for lb, p in CARDS]
for TAG, m in meas.items():
    json.dump(m, open(OUT + '/%s_chart.json' % TAG, 'w'), indent=1)
L('POLISH_DONE')
