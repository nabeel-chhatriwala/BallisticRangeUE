# LAKE: /Game/BRWater/** content (textures, sounds, materials). Shadow project, GPU mode (shader compiles):
#   lk.sh gpu build_content.py          options via ue_scripts/lake/out/content_opts.json {"only": "tex,audio,mat,fx"}
# Materials (all logic in Custom HLSL nodes, parameters set at runtime by ABRLakeActor / UBRWaterSubsystem from
# Config/BRData/water.json):
#   M_BRW_Water       Single Layer Water surface: FFT wind-wave normals (2 scales x 2 layers, gust patches), wave-sim
#                     normals + WPO (SimTex), analytic Cauchy-Poisson ripple rings (RipTex), shore / crest foam, SLW
#                     scattering / absorption per metre (water.json render.*)
#   M_BRW_WaterUnder  the surface seen from below (Snell's window refracting the world above, total internal reflection)
#   M_BRW_Underwater  post process while the camera is under water (distance fog + depth absorption)
#   M_BRW_ShoreDecal  deferred decal over the lake: wet dark band above the waterline (wave lap), silt bed, caustics
#   FX: M_BRW_FX_Lit (spray atlas / drops / mist billboards), M_BRW_FX_Foam (flat surface foam), M_BRW_FX_Masked
#       (dithered underwater bubbles / silt, absorbed by the water) + MI_BRW_* used by FBRWaterFx
import json, os, unreal
L = unreal.log
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MP = unreal.MaterialProperty
ST = unreal.MaterialSamplerType
HERE = 'C:/Users/confido_employee/ue_scripts/lake'
ROOT = '/Game/BRWater'
TDIR, ADIR, MDIR, FXDIR = ROOT + '/Textures', ROOT + '/Audio', ROOT + '/Materials', ROOT + '/FX'
try:
    OPTS = json.load(open(HERE + '/out/content_opts.json'))
except Exception:
    OPTS = {}
ONLY = OPTS.get('only', '')


def want(k):
    return not ONLY or k in ONLY.split(',')


F1, F2, F3, F4 = (unreal.CustomMaterialOutputType.CMOT_FLOAT1, unreal.CustomMaterialOutputType.CMOT_FLOAT2,
                  unreal.CustomMaterialOutputType.CMOT_FLOAT3, unreal.CustomMaterialOutputType.CMOT_FLOAT4)


def E(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def scalar(m, name, val, x, y):
    e = E(m, unreal.MaterialExpressionScalarParameter, x, y)
    e.set_editor_property('parameter_name', name); e.set_editor_property('default_value', val)
    return e


def vec(m, name, val, x, y):
    e = E(m, unreal.MaterialExpressionVectorParameter, x, y)
    e.set_editor_property('parameter_name', name); e.set_editor_property('default_value', unreal.LinearColor(*val))
    return e


def texobj(m, name, t, stype, x, y):
    e = E(m, unreal.MaterialExpressionTextureObjectParameter, x, y)
    e.set_editor_property('parameter_name', name)
    if t is not None:
        e.set_editor_property('texture', t)
    e.set_editor_property('sampler_type', stype)
    return e


def custom(m, code, inputs, otype, x, y, desc='c', outs=()):
    c = E(m, unreal.MaterialExpressionCustom, x, y)
    c.set_editor_property('code', code)
    c.set_editor_property('output_type', otype)
    c.set_editor_property('description', desc)
    ins = []
    for n in inputs:
        ci = unreal.CustomInput(); ci.set_editor_property('input_name', n); ins.append(ci)
    c.set_editor_property('inputs', ins)
    if outs:
        ol = []
        for n, t in outs:
            co = unreal.CustomOutput(); co.set_editor_property('output_name', n); co.set_editor_property('output_type', t); ol.append(co)
        c.set_editor_property('additional_outputs', ol)
    return c


def wire(node, pairs):
    for name, src, out in pairs:
        if not MEL.connect_material_expressions(src, out, node, name):
            L('LAKE WIRE FAILED %s.%s -> %s' % (src.get_name(), out, name))


def new_mat(name, folder):
    path = folder + '/' + name
    if eal.does_asset_exist(path):
        m = eal.load_asset(path)
        MEL.delete_all_material_expressions(m)
        return m
    return AT.create_asset(name, folder, unreal.Material, unreal.MaterialFactoryNew())


def setp(obj, prop, val):
    try:
        obj.set_editor_property(prop, val)
    except Exception as ex:
        L('LAKE setp %s.%s failed: %s' % (obj.get_name(), prop, ex))


def finish(m):
    MEL.recompile_material(m)
    eal.save_loaded_asset(m)
    L('LAKE material %s compiled + saved' % m.get_name())


def ensure_dir(d):
    if not eal.does_directory_exist(d):
        eal.make_directory(d)


# ------------------------------------------------------------------------------------------------------------ import
def import_files(files, dest, kind):
    tasks = []
    for src, name in files:
        t = unreal.AssetImportTask()
        t.set_editor_property('filename', src)
        t.set_editor_property('destination_path', dest)
        t.set_editor_property('destination_name', name)
        t.set_editor_property('replace_existing', True)
        t.set_editor_property('automated', True)
        t.set_editor_property('save', False)
        tasks.append(t)
    AT.import_asset_tasks(tasks)
    out = {}
    for src, name in files:
        a = eal.load_asset(dest + '/' + name)
        out[name] = a
        L('LAKE import %s -> %s' % (src, a.get_path_name() if a else None))
    return out


def import_textures():
    ensure_dir(TDIR)
    names = ['T_BRW_WaveN', 'T_BRW_DetailN', 'T_BRW_Foam', 'T_BRW_Caustics', 'T_BRW_Spray']
    tex = import_files([(HERE + '/tex/%s.png' % n, n) for n in names], TDIR, 'tex')
    TC = unreal.TextureCompressionSettings
    for n, t in tex.items():
        if not t:
            continue
        if n in ('T_BRW_WaveN', 'T_BRW_DetailN'):
            setp(t, 'compression_settings', TC.TC_NORMALMAP); setp(t, 'srgb', False)
        elif n == 'T_BRW_Caustics':
            setp(t, 'compression_settings', TC.TC_GRAYSCALE); setp(t, 'srgb', False)
        elif n == 'T_BRW_Foam':
            setp(t, 'compression_settings', TC.TC_DEFAULT); setp(t, 'srgb', False)
        else:
            setp(t, 'compression_settings', TC.TC_DEFAULT); setp(t, 'srgb', True)
        eal.save_loaded_asset(t)
    return tex


def import_audio():
    ensure_dir(ADIR)
    files = sorted(f for f in os.listdir(HERE + '/audio') if f.endswith('.wav'))
    snd = import_files([(HERE + '/audio/' + f, 'SW_BRW_' + f[:-4]) for f in files], ADIR, 'audio')
    for n, s in snd.items():
        if s:
            eal.save_loaded_asset(s)


def T(name):
    return eal.load_asset(TDIR + '/' + name)


# ----------------------------------------------------------------------------------------------------------- water
WATER_PS = r"""
float2 P = WP.xy;
float t = SimTime;
float2 wd = Wind.xy; float wl = length(wd); wd = wl > 1e-3 ? wd / wl : float2(1.0, 0.0);
float ws = Wind.z;
float2 wx = wd, wy = float2(-wd.y, wd.x);
float2 pm = P * 0.01;
float2 q = float2(dot(pm, wx), dot(pm, wy));
float camDist = length(WP - CP) * 0.01;
float pix = max(max(length(ddx(pm)), length(ddy(pm))), 1e-4);
// gust patches (cat's paws) drifting downwind
float2 gq = (q - float2(t * (0.5 + 0.6 * ws), 0.0)) / GustPatch;
float g1 = FoamTex.SampleLevel(FoamTexSampler, gq, 2.5).g;
float g2 = FoamTex.SampleLevel(FoamTexSampler, gq * 0.37 + 0.31, 2.5).g;
float gustK = saturate(0.5 + 1.6 * (g1 * 0.6 + g2 * 0.4 - 0.45) * (0.7 + Wind.w));
float windK = NormalK * clamp(0.08 + ws / 5.5, 0.06, 1.8) * lerp(0.35, 1.3, gustK);
// wind-wave layers, advected downwind (phase speed of the 0.5..1 m chop ~0.9..1.2 m/s)
float2 u1 = q / WaveTile - float2(t * 0.24, 0.0);
float2 u2 = float2(q.x * 0.8 - q.y * 0.6, q.x * 0.6 + q.y * 0.8) / (WaveTile * 0.63) - float2(t * 0.19, -t * 0.04);
float2 u3 = q / DetailTile - float2(t * 0.38, -t * 0.06);
float2 u4 = float2(q.x * 0.5 + q.y * 0.866, -q.x * 0.866 + q.y * 0.5) / (DetailTile * 0.71) - float2(t * 0.27, t * 0.14);
float2 s1 = WaveN.Sample(WaveNSampler, u1).rg * 2.0 - 1.0;
float2 s2 = WaveN.Sample(WaveNSampler, u2).rg * 2.0 - 1.0;
float2 s3 = DetailN.Sample(DetailNSampler, u3).rg * 2.0 - 1.0;
float2 s4 = DetailN.Sample(DetailNSampler, u4).rg * 2.0 - 1.0;
s2 = float2(s2.x * 0.8 + s2.y * 0.6, -s2.x * 0.6 + s2.y * 0.8);
s4 = float2(s4.x * 0.5 - s4.y * 0.866, s4.x * 0.866 + s4.y * 0.5);
float2 sw = -((s1 * 0.62 + s2 * 0.45) * windK + (s3 + s4) * 0.55 * windK * lerp(0.5, 1.0, gustK));
float2 slope = sw.x * wx + sw.y * wy;
// wave sim (explosions, splashes, floaters, wading)
float sdx, sdy; SimTex.GetDimensions(sdx, sdy);
float2 suv = (P - SimRect.xy) / SimRect.zw;
float2 st = float2(1.0 / sdx, 1.0 / sdy);
float cellm = SimRect.z / sdx * 0.01;
float hL = SimTex.SampleLevel(SimTexSampler, suv - float2(st.x, 0), 0).r;
float hR = SimTex.SampleLevel(SimTexSampler, suv + float2(st.x, 0), 0).r;
float hD = SimTex.SampleLevel(SimTexSampler, suv - float2(0, st.y), 0).r;
float hU = SimTex.SampleLevel(SimTexSampler, suv + float2(0, st.y), 0).r;
float2 simS = float2(hR - hL, hU - hD) / (2.0 * cellm) * SimK;
// ripple rings (Cauchy-Poisson: local wavenumber k = g t^2 / 4 r^2, phase g t^2 / 4 r), band-limited + anti-aliased
float2 rs = 0;
int nr = (int)NumRip;
float kAA = 3.14159 / max(pix * 2.2, 0.003);
for (int i = 0; i < nr; i++)
{
    float4 r = RipTex.Load(int3(i, 0, 0));
    float age = t - r.z;
    if (age <= 0.0 || age > 9.0) continue;
    float2 d = (P - r.xy) * 0.01;
    float dist = length(d) + 0.02;
    float k = 9.81 * age * age / (4.0 * dist * dist);
    float ph = k * dist;
    float w = smoothstep(2.5, 8.0, k) * (1.0 - smoothstep(0.35 * kAA, kAA, k)) * (1.0 - smoothstep(200.0, 400.0, k));
    float a = r.w * 0.0024 * RipK * w / (0.2 + dist) * exp(-age * 0.42);
    rs += (d / dist) * (a * k * cos(ph));
}
float2 S = slope + simS + rs;
// foam: shoreline lap + breaking sim crests
float idx, idy; InfoTex.GetDimensions(idx, idy);
float2 iuv = (P - InfoRect.xy) / InfoRect.zw;
float depthM = InfoTex.SampleLevel(InfoTexSampler, iuv, 0).r;
float fn = FoamTex.Sample(FoamTexSampler, pm * 0.8 + wd * t * 0.03).r;
float fn2 = FoamTex.Sample(FoamTexSampler, pm * 0.33 - wd * t * 0.02).g;
float shore = ShoreFoam * (1.0 - smoothstep(0.004, 0.07, depthM + 0.02 * sin(t * 1.3 + pm.x * 1.7 + pm.y))) * fn * saturate(fn2 * 1.6);
float crest = smoothstep(0.12, 0.35, length(simS)) * FoamTex.Sample(FoamTexSampler, pm * 1.1).r;
Fo = saturate(shore + crest);
// roughness: unresolved slopes add up with distance / footprint (glitter -> sheen)
Ro = saturate(lerp(Rough, RoughFar, saturate(camDist / 70.0)) + 0.015 * windK + 0.25 * saturate(pix - 0.02) + 0.3 * Fo);
float3 n = float3(-S.x, -S.y, 1.0);
return normalize(n);
"""
WATER_VS = r"""
float2 suv = (WP.xy - SimRect.xy) / SimRect.zw;
float h = SimTex.SampleLevel(SimTexSampler, suv, 0).r;
return float3(0.0, 0.0, h * 100.0);
"""
PERCM = r"""return V * 0.01;"""


def common_params(m, x=-2400):
    P = {}
    for i, (n, v) in enumerate([('SimTime', 0.0), ('NumRip', 0.0), ('Level', -45.0), ('NormalK', 1.0), ('WaveTile', 4.0), ('DetailTile', 0.9),
                                ('RipK', 1.0), ('SimK', 1.0), ('ShoreFoam', 0.35), ('GustPatch', 28.0), ('Rough', 0.035), ('RoughFar', 0.09),
                                ('CamDepth', -1.0), ('WetCm', 28.0), ('WetDarken', 0.55), ('Silt', 0.8), ('Caustics', 0.9), ('PhaseG', 0.25)]):
        P[n] = scalar(m, n, v, x, -1600 + i * 60)
    for i, (n, v) in enumerate([('Wind', (0, -1, 4, 0.25)), ('SimRect', (10600, -3000, 18800, 8200)), ('InfoRect', (10575, -3025, 18850, 8250)),
                                ('Scatter', (0.06, 0.09, 0.075, 0)), ('Absorb', (0.42, 0.16, 0.30, 0)), ('BehindScale', (1, 1, 1, 0)),
                                ('FoamColor', (0.82, 0.84, 0.8, 1)), ('SiltColor', (0.16, 0.14, 0.10, 1)), ('UwFog', (0.55, 0.32, 0.38, 0)),
                                ('UwColor', (0.05, 0.09, 0.07, 1))]):
        P[n] = vec(m, n, v, x - 300, -1600 + i * 90)
    return P


def build_water(tex):
    m = new_mat('M_BRW_Water', MDIR)
    setp(m, 'blend_mode', unreal.BlendMode.BLEND_OPAQUE)
    setp(m, 'shading_model', unreal.MaterialShadingModel.MSM_SINGLE_LAYER_WATER)
    setp(m, 'refraction_method', unreal.RefractionMode.RM_PIXEL_NORMAL_OFFSET)
    setp(m, 'max_world_position_offset_displacement', 400.0)
    setp(m, 'used_with_static_lighting', False)
    P = common_params(m)
    wn = texobj(m, 'WaveN', tex.get('T_BRW_WaveN'), ST.SAMPLERTYPE_NORMAL, -2000, -400)
    dn = texobj(m, 'DetailN', tex.get('T_BRW_DetailN'), ST.SAMPLERTYPE_NORMAL, -2000, -250)
    ft = texobj(m, 'FoamTex', tex.get('T_BRW_Foam'), ST.SAMPLERTYPE_LINEAR_COLOR, -2000, -100)
    sim = texobj(m, 'SimTex', None, ST.SAMPLERTYPE_LINEAR_COLOR, -2000, 50)
    rip = texobj(m, 'RipTex', None, ST.SAMPLERTYPE_LINEAR_COLOR, -2000, 200)
    inf = texobj(m, 'InfoTex', None, ST.SAMPLERTYPE_LINEAR_COLOR, -2000, 350)
    wp = E(m, unreal.MaterialExpressionWorldPosition, -2000, 500)
    cp = E(m, unreal.MaterialExpressionCameraPositionWS, -2000, 600)
    c = custom(m, WATER_PS, ['WP', 'CP', 'WaveN', 'DetailN', 'FoamTex', 'SimTex', 'RipTex', 'InfoTex', 'SimTime', 'Wind', 'SimRect', 'InfoRect', 'NumRip',
                             'NormalK', 'WaveTile', 'DetailTile', 'RipK', 'SimK', 'ShoreFoam', 'GustPatch', 'Rough', 'RoughFar'],
               F3, -1200, -200, 'water_ps', outs=[('Ro', F1), ('Fo', F1)])
    wire(c, [('WP', wp, ''), ('CP', cp, ''), ('WaveN', wn, ''), ('DetailN', dn, ''), ('FoamTex', ft, ''), ('SimTex', sim, ''), ('RipTex', rip, ''),
             ('InfoTex', inf, ''), ('Wind', P['Wind'], 'RGBA'), ('SimRect', P['SimRect'], 'RGBA'), ('InfoRect', P['InfoRect'], 'RGBA')] +
         [(k, P[k], '') for k in ('SimTime', 'NumRip', 'NormalK', 'WaveTile', 'DetailTile', 'RipK', 'SimK', 'ShoreFoam', 'GustPatch', 'Rough', 'RoughFar')])
    MEL.connect_material_property(c, '', MP.MP_NORMAL)
    MEL.connect_material_property(c, 'Ro', MP.MP_ROUGHNESS)
    MEL.connect_material_property(c, 'Fo', MP.MP_OPACITY)
    MEL.connect_material_property(P['FoamColor'], 'RGB', MP.MP_BASE_COLOR)
    sp = E(m, unreal.MaterialExpressionConstant, -600, 200); sp.set_editor_property('r', 0.255)
    MEL.connect_material_property(sp, '', MP.MP_SPECULAR)
    ior = E(m, unreal.MaterialExpressionConstant, -600, 300); ior.set_editor_property('r', 1.33)
    MEL.connect_material_property(ior, '', MP.MP_REFRACTION)
    v = custom(m, WATER_VS, ['WP', 'SimTex', 'SimRect'], F3, -1200, 500, 'water_vs')
    wire(v, [('WP', wp, ''), ('SimTex', sim, ''), ('SimRect', P['SimRect'], 'RGBA')])
    MEL.connect_material_property(v, '', MP.MP_WORLD_POSITION_OFFSET)
    out = E(m, unreal.MaterialExpressionSingleLayerWaterMaterialOutput, -300, 700)
    cs = custom(m, PERCM, ['V'], F3, -700, 650, 'scatter_percm'); wire(cs, [('V', P['Scatter'], 'RGB')])
    ca = custom(m, PERCM, ['V'], F3, -700, 750, 'absorb_percm'); wire(ca, [('V', P['Absorb'], 'RGB')])
    wire(out, [('ScatteringCoefficients', cs, ''), ('AbsorptionCoefficients', ca, ''), ('PhaseG', P['PhaseG'], ''),
               ('ColorScaleBehindWater', P['BehindScale'], 'RGB')])
    finish(m)


UNDER_PS = r"""
// looking up at the surface from below: Snell's window (the refracted world above, IOR 1/1.33) inside ~48.6 deg of the
// vertical, total internal reflection (the dark water below) outside it; ripples wobble the window edge
float3 v = normalize(WP - CP);
float2 pm = WP.xy * 0.01;
float2 s = (WaveN.Sample(WaveNSampler, pm / 4.0 - float2(SimTime * 0.2, 0)).rg * 2.0 - 1.0) * 0.5;
float up = saturate(v.z + s.x * 0.06 + s.y * 0.04);          // cos of the angle from the vertical
float win = smoothstep(0.62, 0.70, up);                        // 1 inside Snell's window
float dist = length(WP - CP) * 0.01;
float fogA = 1.0 - exp(-UwFog.g * dist * 0.6);
float3 col = UwColor.rgb / max(EA, 1e-6);
float rim = smoothstep(0.58, 0.66, up) * (1.0 - smoothstep(0.66, 0.74, up));   // bright ring at the window edge
Op = saturate(lerp(0.92, 0.08, win) + fogA * 0.6);
return col * (lerp(0.55, 1.0, win) + rim * 2.0);
"""


def build_under(tex):
    m = new_mat('M_BRW_WaterUnder', MDIR)
    setp(m, 'blend_mode', unreal.BlendMode.BLEND_TRANSLUCENT)
    setp(m, 'shading_model', unreal.MaterialShadingModel.MSM_UNLIT)
    setp(m, 'refraction_method', unreal.RefractionMode.RM_INDEX_OF_REFRACTION)
    P = common_params(m)
    wn = texobj(m, 'WaveN', tex.get('T_BRW_WaveN'), ST.SAMPLERTYPE_NORMAL, -2000, -400)
    wp = E(m, unreal.MaterialExpressionWorldPosition, -2000, 500)
    cp = E(m, unreal.MaterialExpressionCameraPositionWS, -2000, 600)
    ea = E(m, unreal.MaterialExpressionEyeAdaptation, -2000, 700)
    c = custom(m, UNDER_PS, ['WP', 'CP', 'WaveN', 'SimTime', 'UwFog', 'UwColor', 'EA'], F3, -1200, -200, 'under_ps', outs=[('Op', F1)])
    wire(c, [('WP', wp, ''), ('CP', cp, ''), ('WaveN', wn, ''), ('SimTime', P['SimTime'], ''), ('UwFog', P['UwFog'], 'RGB'), ('UwColor', P['UwColor'], 'RGB'),
             ('EA', ea, '')])
    MEL.connect_material_property(c, '', MP.MP_EMISSIVE_COLOR)
    MEL.connect_material_property(c, 'Op', MP.MP_OPACITY)
    ior = E(m, unreal.MaterialExpressionConstant, -600, 300); ior.set_editor_property('r', 0.75)
    MEL.connect_material_property(ior, '', MP.MP_REFRACTION)
    finish(m)


UW_PP = r"""
float d = SD * 0.01;
float3 tr = exp(-UwFog.rgb * d);
float below = max(Level - WP.z, 0.0) * 0.01 + max(CamDepth, 0.0) * 0.01;
float3 light = exp(-Absorb.rgb * below * 0.6);
float3 fogc = UwColor.rgb * exp(-Absorb.rgb * max(CamDepth, 0.0) * 0.01) / max(EA, 1e-6);
return Col.rgb * light * tr + fogc * (1.0 - tr);
"""


def build_pp():
    m = new_mat('M_BRW_Underwater', MDIR)
    setp(m, 'material_domain', unreal.MaterialDomain.MD_POST_PROCESS)
    setp(m, 'blendable_location', unreal.BlendableLocation.BL_SCENE_COLOR_BEFORE_DOF)
    P = common_params(m)
    st = E(m, unreal.MaterialExpressionSceneTexture, -2000, 0)
    setp(st, 'scene_texture_id', unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0)
    sd = E(m, unreal.MaterialExpressionSceneDepth, -2000, 150)
    wp = E(m, unreal.MaterialExpressionWorldPosition, -2000, 300)
    ea = E(m, unreal.MaterialExpressionEyeAdaptation, -2000, 450)
    c = custom(m, UW_PP, ['Col', 'SD', 'WP', 'EA', 'UwFog', 'UwColor', 'Absorb', 'Level', 'CamDepth'], F3, -1000, 0, 'uw_pp')
    wire(c, [('Col', st, 'Color'), ('SD', sd, ''), ('WP', wp, ''), ('EA', ea, ''), ('UwFog', P['UwFog'], 'RGB'), ('UwColor', P['UwColor'], 'RGB'),
             ('Absorb', P['Absorb'], 'RGB'), ('Level', P['Level'], ''), ('CamDepth', P['CamDepth'], '')])
    MEL.connect_material_property(c, '', MP.MP_EMISSIVE_COLOR)
    finish(m)


DECAL = r"""
float h = WP.z - Level;                     // cm above the still level (negative = lake bed)
float2 pm = WP.xy * 0.01;
float2 iuv = (WP.xy - InfoRect.xy) / InfoRect.zw;
float depthM = InfoTex.SampleLevel(InfoTexSampler, iuv, 0).r;           // still depth at this XY (negative = dry ground)
float near = smoothstep(-1.4, -0.7, depthM) * step(0.0, iuv.x) * step(iuv.x, 1.0) * step(0.0, iuv.y) * step(iuv.y, 1.0);
float n1 = FoamTex.Sample(FoamTexSampler, pm * 0.31).g;
float n2 = FoamTex.Sample(FoamTexSampler, pm * 2.3).b;
float n3 = FoamTex.Sample(FoamTexSampler, pm * 0.07).g;
float band = WetCm * (0.55 + 0.9 * n1) + 2.5 * sin(SimTime * 0.8 + pm.x * 0.6 + pm.y * 0.4);
float wet = (1.0 - smoothstep(band * 0.3, band, h)) * near;
float silt = smoothstep(3.0, 45.0, -h) * near;
float3 mud = SiltColor.rgb * lerp(0.45, 0.75, n2) ;
float3 bed = SiltColor.rgb * lerp(0.75, 1.25, n2) * lerp(0.85, 1.15, n3);
float3 col = lerp(mud, bed, silt);
// caustics on the bed in the shallows: two layers drifting, min-combined (network), fading with depth
float2 cu = pm / 1.6;
float c1 = CausTex.Sample(CausTexSampler, cu + float2(SimTime * 0.031, SimTime * 0.012)).r;
float c2 = CausTex.Sample(CausTexSampler, cu * 0.83 + float2(-SimTime * 0.022, SimTime * 0.027) + 0.37).r;
float caus = min(c1, c2) * Caustics * smoothstep(2.0, 25.0, -h) * (1.0 - smoothstep(90.0, 240.0, -h)) * near;
col = saturate(col * (1.0 + 3.0 * caus));
Op = saturate(wet * WetDarken * (1.0 - silt) + silt * Silt);
Ro = lerp(0.28, 0.75, silt);
return col;
"""


def build_decal(tex):
    m = new_mat('M_BRW_ShoreDecal', MDIR)
    setp(m, 'material_domain', unreal.MaterialDomain.MD_DEFERRED_DECAL)
    setp(m, 'blend_mode', unreal.BlendMode.BLEND_TRANSLUCENT)
    P = common_params(m)
    ft = texobj(m, 'FoamTex', tex.get('T_BRW_Foam'), ST.SAMPLERTYPE_LINEAR_COLOR, -2000, -100)
    ct = texobj(m, 'CausTex', tex.get('T_BRW_Caustics'), ST.SAMPLERTYPE_GRAYSCALE, -2000, 0)
    inf = texobj(m, 'InfoTex', None, ST.SAMPLERTYPE_LINEAR_COLOR, -2000, 350)
    wp = E(m, unreal.MaterialExpressionWorldPosition, -2000, 500)
    c = custom(m, DECAL, ['WP', 'FoamTex', 'CausTex', 'InfoTex', 'InfoRect', 'Level', 'WetCm', 'WetDarken', 'SiltColor', 'Silt', 'Caustics', 'SimTime'],
               F3, -1000, 0, 'shore_decal', outs=[('Op', F1), ('Ro', F1)])
    wire(c, [('WP', wp, ''), ('FoamTex', ft, ''), ('CausTex', ct, ''), ('InfoTex', inf, ''), ('InfoRect', P['InfoRect'], 'RGBA'),
             ('SiltColor', P['SiltColor'], 'RGB')] + [(k, P[k], '') for k in ('Level', 'WetCm', 'WetDarken', 'Silt', 'Caustics', 'SimTime')])
    MEL.connect_material_property(c, '', MP.MP_BASE_COLOR)
    MEL.connect_material_property(c, 'Op', MP.MP_OPACITY)
    MEL.connect_material_property(c, 'Ro', MP.MP_ROUGHNESS)
    finish(m)


# ---------------------------------------------------------------------------------------------------------------- FX
# per-instance custom data (FBRWaterFx::Render): 0 size cm, 1 rotation | streak pivot, 2-4 rgb, 5 alpha, 6 cell / frame,
# 7 streak length cm (0 = camera-facing)
WPO_CODE = r"""
float2 c = UV - 0.5;
float3 R = ResolvedView.ViewToTranslatedWorld[0].xyz;
float3 U = ResolvedView.ViewToTranslatedWorld[1].xyz;
float3 F = ResolvedView.ViewToTranslatedWorld[2].xyz;
float3 o;
if (C7 > 0.0) {
  float3 ax = normalize(AX);
  float3 w = cross(ax, F);
  w = dot(w, w) > 1e-6 ? normalize(w) : U;
  o = ax * (UV.x - C1) * C7 + w * c.y * C0;
} else {
  float s, co; sincos(C1, s, co);
  float2 r = float2(c.x * co - c.y * s, c.x * s + c.y * co);
  o = (R * r.x - U * r.y) * C0;
}
return o - LPW;
"""
FX_LIT = r"""
float4 tx = float4(1, 1, 1, 1);
float2 uv = clamp(UV, 0.002, 0.998);
if (Proc < 0.5)
{
    float cell = floor(C6 + 0.5);
    float2 cc = float2(fmod(cell, Cols), floor(cell / Cols));
    tx = Tex.Sample(TexSampler, (cc + uv) / float2(Cols, Rows));
}
else if (Proc < 1.5)
{
    float r = length(UV - 0.5) * 2.0;
    tx.a = saturate(1.0 - r * r) * saturate((1.0 - r) * 4.0);
}
else
{
    float n = Cols * Rows;
    float f = saturate(C6) * (n - 1.0);
    float f0 = floor(f); float fr = f - f0; float f1 = min(f0 + 1.0, n - 1.0);
    float2 a0 = (float2(fmod(f0, Cols), floor(f0 / Cols)) + uv) / float2(Cols, Rows);
    float2 a1 = (float2(fmod(f1, Cols), floor(f1 / Cols)) + uv) / float2(Cols, Rows);
    tx = lerp(Tex.SampleLevel(TexSampler, a0, 1.0), Tex.SampleLevel(TexSampler, a1, 1.0), fr);
    float2 e = min(UV, 1.0 - UV);
    tx.a *= smoothstep(0.0, 0.14, e.x) * smoothstep(0.0, 0.14, e.y);
}
float near = saturate((PD - NearA) / max(NearB - NearA, 1.0));
float soft = saturate((SD - PD) / SoftDist);
Op = saturate(tx.a * C5 * near * soft * OpacityGain);
return float3(C2, C3, C4) * lerp(0.85, 1.1, tx.r);
"""
FX_FOAM = r"""
float2 c = UV - 0.5;
float r = length(c) * 2.0;
float f = Tex.Sample(TexSampler, UV * Tile + C6 * 0.37).r;
float b = Tex.Sample(TexSampler, UV * Tile * 0.35 + 0.5).g;
float fall = saturate(1.0 - r) * saturate((1.0 - r) * 2.5);
Op = saturate(f * (0.6 + 0.8 * b) * fall * C5 * 1.6);
return float3(C2, C3, C4);
"""
FX_MASK = r"""
float a;
float2 uv = clamp(UV, 0.002, 0.998);
if (Proc < 1.5)
{
    float r = length(UV - 0.5) * 2.0;
    a = saturate(1.0 - r * r) * saturate((1.0 - r) * 3.0);
}
else
{
    float n = Cols * Rows;
    float f = saturate(C6) * (n - 1.0);
    float f0 = floor(f);
    float2 a0 = (float2(fmod(f0, Cols), floor(f0 / Cols)) + uv) / float2(Cols, Rows);
    a = Tex.SampleLevel(TexSampler, a0, 1.0).a;
    float2 e = min(UV, 1.0 - UV);
    a *= smoothstep(0.0, 0.14, e.x) * smoothstep(0.0, 0.14, e.y);
}
// temporal interleaved-gradient dither (TSR resolves it into soft translucency)
float2 sp = Parameters.SvPosition.xy + float(ResolvedView.StateFrameIndexMod8) * float2(5.588238, 3.7);
float ign = frac(52.9829189 * frac(dot(sp, float2(0.06711056, 0.00583715))));
Op = saturate(a * C5) > ign ? 1.0 : 0.0;
return float3(C2, C3, C4);
"""


def fx_common(m, billboard=True):
    setp(m, 'used_with_instanced_static_meshes', True)
    setp(m, 'two_sided', True)
    setp(m, 'max_world_position_offset_displacement', 3000.0)
    C = {}
    for i in range(8):
        e = E(m, unreal.MaterialExpressionPerInstanceCustomData, -1500, -600 + i * 80)
        e.set_editor_property('data_index', i)
        C['C%d' % i] = e
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1500, -800)
    if billboard:
        lp = E(m, unreal.MaterialExpressionLocalPosition, -1800, 200)
        lpw = E(m, unreal.MaterialExpressionTransform, -1500, 200)
        lpw.set_editor_property('transform_source_type', unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL)
        lpw.set_editor_property('transform_type', unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD)
        MEL.connect_material_expressions(lp, '', lpw, '')
        x = E(m, unreal.MaterialExpressionConstant3Vector, -1800, 300); x.set_editor_property('constant', unreal.LinearColor(1, 0, 0, 0))
        ax = E(m, unreal.MaterialExpressionTransform, -1500, 300)
        ax.set_editor_property('transform_source_type', unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL)
        ax.set_editor_property('transform_type', unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD)
        MEL.connect_material_expressions(x, '', ax, '')
        w = custom(m, WPO_CODE, ['UV', 'LPW', 'AX', 'C0', 'C1', 'C7'], F3, -1000, 200, 'fx_wpo')
        wire(w, [('UV', uv, ''), ('LPW', lpw, ''), ('AX', ax, ''), ('C0', C['C0'], ''), ('C1', C['C1'], ''), ('C7', C['C7'], '')])
        MEL.connect_material_property(w, '', MP.MP_WORLD_POSITION_OFFSET)
    pd = E(m, unreal.MaterialExpressionPixelDepth, -1500, 450)
    return C, uv, pd


def build_fx(tex):
    ensure_dir(FXDIR)
    smoke = eal.load_asset('/Game/Imported/Textures/fx/smoke_flipbook')
    # lit translucent billboards
    m = new_mat('M_BRW_FX_Lit', FXDIR)
    setp(m, 'blend_mode', unreal.BlendMode.BLEND_TRANSLUCENT)
    setp(m, 'shading_model', unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    setp(m, 'translucency_lighting_mode', unreal.TranslucencyLightingMode.TLM_VOLUMETRIC_DIRECTIONAL)
    C, uv, pd = fx_common(m)
    tx = texobj(m, 'Tex', tex.get('T_BRW_Spray'), ST.SAMPLERTYPE_COLOR, -1500, -1000)
    S = {n: scalar(m, n, v, -1800, -1000 + i * 70) for i, (n, v) in enumerate([('Cols', 4.0), ('Rows', 4.0), ('Proc', 0.0), ('NearA', 12.0), ('NearB', 40.0),
                                                                               ('SoftDist', 12.0), ('OpacityGain', 1.0)])}
    sd = E(m, unreal.MaterialExpressionSceneDepth, -1500, 650)
    c = custom(m, FX_LIT, ['UV', 'Tex', 'C2', 'C3', 'C4', 'C5', 'C6', 'PD', 'SD'] + list(S), F3, -700, -400, 'fx_lit', outs=[('Op', F1)])
    wire(c, [('UV', uv, ''), ('Tex', tx, ''), ('PD', pd, ''), ('SD', sd, '')] + [(k, C[k], '') for k in ('C2', 'C3', 'C4', 'C5', 'C6')] + [(k, v, '') for k, v in S.items()])
    MEL.connect_material_property(c, '', MP.MP_BASE_COLOR)
    MEL.connect_material_property(c, 'Op', MP.MP_OPACITY)
    r = E(m, unreal.MaterialExpressionConstant, -400, 0); r.set_editor_property('r', 0.3)
    MEL.connect_material_property(r, '', MP.MP_ROUGHNESS)
    finish(m)
    # flat foam on the water surface
    f = new_mat('M_BRW_FX_Foam', FXDIR)
    setp(f, 'blend_mode', unreal.BlendMode.BLEND_TRANSLUCENT)
    setp(f, 'shading_model', unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    setp(f, 'translucency_lighting_mode', unreal.TranslucencyLightingMode.TLM_SURFACE)
    Cf, uvf, _ = fx_common(f, billboard=False)
    txf = texobj(f, 'Tex', tex.get('T_BRW_Foam'), ST.SAMPLERTYPE_LINEAR_COLOR, -1500, -1000)
    tile = scalar(f, 'Tile', 1.5, -1800, -1000)
    cf = custom(f, FX_FOAM, ['UV', 'Tex', 'Tile', 'C2', 'C3', 'C4', 'C5', 'C6'], F3, -700, -400, 'fx_foam', outs=[('Op', F1)])
    wire(cf, [('UV', uvf, ''), ('Tex', txf, ''), ('Tile', tile, '')] + [(k, Cf[k], '') for k in ('C2', 'C3', 'C4', 'C5', 'C6')])
    MEL.connect_material_property(cf, '', MP.MP_BASE_COLOR)
    MEL.connect_material_property(cf, 'Op', MP.MP_OPACITY)
    r = E(f, unreal.MaterialExpressionConstant, -400, 0); r.set_editor_property('r', 0.45)
    MEL.connect_material_property(r, '', MP.MP_ROUGHNESS)
    finish(f)
    # masked (dithered) underwater particles: drawn in the base pass, so the water absorbs / scatters them
    k = new_mat('M_BRW_FX_Masked', FXDIR)
    setp(k, 'blend_mode', unreal.BlendMode.BLEND_MASKED)
    setp(k, 'shading_model', unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    Ck, uvk, _ = fx_common(k)
    txk = texobj(k, 'Tex', smoke, ST.SAMPLERTYPE_COLOR, -1500, -1000)
    Sk = {n: scalar(k, n, v, -1800, -1000 + i * 70) for i, (n, v) in enumerate([('Cols', 8.0), ('Rows', 8.0), ('Proc', 1.0)])}
    ck = custom(k, FX_MASK, ['UV', 'Tex', 'C2', 'C3', 'C4', 'C5', 'C6'] + list(Sk), F3, -700, -400, 'fx_mask', outs=[('Op', F1)])
    wire(ck, [('UV', uvk, ''), ('Tex', txk, '')] + [(kk, Ck[kk], '') for kk in ('C2', 'C3', 'C4', 'C5', 'C6')] + [(kk, v, '') for kk, v in Sk.items()])
    MEL.connect_material_property(ck, '', MP.MP_BASE_COLOR)
    MEL.connect_material_property(ck, 'Op', MP.MP_OPACITY_MASK)
    r = E(k, unreal.MaterialExpressionConstant, -400, 0); r.set_editor_property('r', 0.5)
    MEL.connect_material_property(r, '', MP.MP_ROUGHNESS)
    finish(k)

    def mi(name, parent, texp=None, sc=None):
        path = FXDIR + '/' + name
        x = eal.load_asset(path) if eal.does_asset_exist(path) else AT.create_asset(name, FXDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
        MEL.set_material_instance_parent(x, parent)
        MEL.clear_all_material_instance_parameters(x)
        if texp is not None:
            MEL.set_material_instance_texture_parameter_value(x, 'Tex', texp)
        for kk, v in (sc or {}).items():
            MEL.set_material_instance_scalar_parameter_value(x, kk, float(v))
        MEL.update_material_instance(x)
        eal.save_loaded_asset(x)
    mi('MI_BRW_Spray', m, tex.get('T_BRW_Spray'), {'Cols': 4, 'Rows': 4, 'Proc': 0})
    mi('MI_BRW_Drop', m, None, {'Proc': 1, 'NearA': 5, 'NearB': 15, 'SoftDist': 2})
    mi('MI_BRW_Mist', m, smoke, {'Cols': 8, 'Rows': 8, 'Proc': 2, 'NearA': 30, 'NearB': 120, 'SoftDist': 40, 'OpacityGain': 0.8})
    mi('MI_BRW_Foam', f, tex.get('T_BRW_Foam'), {'Tile': 1.5})
    mi('MI_BRW_Bubble', k, None, {'Proc': 1})
    mi('MI_BRW_Mud', k, smoke, {'Cols': 8, 'Rows': 8, 'Proc': 2})
    L('LAKE fx materials done')


# ---------------------------------------------------------------------------------------------------------------- main
ensure_dir(ROOT); ensure_dir(MDIR)
tex = {}
if want('tex'):
    tex = import_textures()
else:
    tex = {n: T(n) for n in ['T_BRW_WaveN', 'T_BRW_DetailN', 'T_BRW_Foam', 'T_BRW_Caustics', 'T_BRW_Spray']}
if want('audio'):
    import_audio()
if want('mat'):
    build_water(tex)
    build_under(tex)
    build_pp()
    build_decal(tex)
if want('fx'):
    build_fx(tex)
L('LAKE content done')
