# Render-stack polish helpers (polish agent). Generic property application on the Range_Terrain lighting actors.
#   params = {"<ActorLabel>[.<component attr>]": {"prop": value, ...}, ...}
#   - "PostProcess_Range.settings": PostProcessSettings fields (override_<name> is switched on automatically)
#   - lists of 3/4 numbers -> LinearColor / Color / Vector by the current property type; "Enum.VALUE" strings -> enums
import math, unreal

L = unreal.log


def _conv(cur, v):
    if isinstance(v, str) and (v.startswith('/Game/') or v.startswith('/Engine/')):   # asset reference (render2)
        return unreal.load_asset(v)
    if isinstance(v, str) and '.' in v and v.split('.')[0][:1].isupper() and hasattr(unreal, v.split('.')[0]):
        en, val = v.split('.', 1)
        return getattr(getattr(unreal, en), val)
    if isinstance(v, (list, tuple)):
        if isinstance(cur, unreal.Color):
            c = list(v) + [255] * (4 - len(v))
            return unreal.Color(r=int(c[0]), g=int(c[1]), b=int(c[2]), a=int(c[3]))
        if isinstance(cur, unreal.LinearColor):
            c = list(v) + [1.0] * (4 - len(v))
            return unreal.LinearColor(*c)
        if isinstance(cur, unreal.Vector4):
            c = list(v) + [1.0] * (4 - len(v))
            return unreal.Vector4(*c)
        if isinstance(cur, unreal.Vector):
            return unreal.Vector(*v)
    if isinstance(cur, unreal.ExponentialHeightFogData) and isinstance(v, dict):
        for k, x in v.items():
            cur.set_editor_property(k, x)
        return cur
    return v


def find_actor(world, label):
    for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
        if a.get_actor_label() == label:
            return a
    return None


def apply_params(world, params):
    for key, props in params.items():
        if key.startswith('_'):
            continue
        label, _, attr = key.partition('.')
        if label == 'SkyAtmo':
            label, attr = 'SkyAtmosphere', 'root'
        a = find_actor(world, label)
        if a is None:
            L('POLISH missing actor %s' % label)
            continue
        if attr == 'settings':
            s = a.get_editor_property('settings')
            for k, v in props.items():
                s.set_editor_property('override_' + k, True)
                s.set_editor_property(k, _conv(s.get_editor_property(k), v))
            a.set_editor_property('settings', s)
            continue
        if attr == 'rotation':
            a.set_actor_rotation(unreal.Rotator(*props), False)
            continue
        if attr == 'comp':
            obj = a.get_component_by_class(unreal.SceneComponent) if False else None
        obj = a if not attr else (a.root_component if attr == 'root' else a.get_editor_property(attr))
        for k, v in props.items():
            try:
                obj.set_editor_property(k, _conv(obj.get_editor_property(k), v))
            except Exception as e:
                L('POLISH failed %s.%s: %s' % (key, k, e))
        if isinstance(obj, unreal.ActorComponent):
            obj.mark_render_state_dirty() if hasattr(obj, 'mark_render_state_dirty') else None
    L('POLISH applied %d groups' % len(params))


# ----------------------------------------------------------------------------------------------- sun / views
def g2u(x, y, z):
    return unreal.Vector(-z * 100.0, x * 100.0, y * 100.0)


def gdir(x, y, z):
    return unreal.Vector(-z, x, y)


def solar(hours):
    lat = math.radians(45.0); dec = math.radians(18.0)
    Hh = math.radians(15.0 * (hours - 13.0))
    sel = math.sin(lat) * math.sin(dec) + math.cos(lat) * math.cos(dec) * math.cos(Hh)
    el = math.asin(sel)
    az = math.atan2(-math.sin(Hh) * math.cos(dec), (math.sin(dec) - sel * math.sin(lat)) / math.cos(lat))
    el = max(el, math.radians(0.6))
    return (math.sin(az) * math.cos(el), math.sin(el), -math.cos(az) * math.cos(el))   # godot, towards the sun


def solar_rot(hours):
    gd = solar(hours)
    f = (gd[2], -gd[0], -gd[1])
    return unreal.Rotator(0, math.degrees(math.asin(f[2])), math.degrees(math.atan2(f[1], f[0])))


VIEWS = {   # godot eye, godot target, vertical fov (tests/range_view.gd)
    'bench': ((0, 1.25, 1.2), (0, 0.9, -200), 55.0),
    'standing': ((0, 1.62, 1.2), (-6, 0.6, -120), 55.0),
    'aerial': ((70, 75, 70), (10, 0, -180), 60.0),
    'lawn': ((2.0, 0.45, -2.2), (5.0, 0.0, -9.0), 60.0),
    'gravel': ((-11.0, 1.6, 0.5), (-12.5, 0.0, -3.5), 60.0),
    'hill': ((0, 1.62, 1.2), (60, 120, -3000), 30.0),
    'shedin': ((-4.0, 1.7, 6.5), (2.0, 1.2, -1.0), 70.0),
    'shed': ((6.5, 1.75, 6.0), (-1.5, 0.9, 0.5), 65.0),
    'table': ((0.0, 1.8, 1.4), (0, 0.9, 3.4), 60.0),
    'scope800': ((0, 1.25, 1.2), (39.19, 1.4, -800), 2.5),
    'sun': ((25.0, 1.7, -20.0), None, 60.0),
}
