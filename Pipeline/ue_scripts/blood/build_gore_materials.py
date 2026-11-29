# W5 BLOODFX: gore cut-face materials built as NEW assets /Game/BRHuman/Blood/M_BRG_Flesh, M_BRG_Bone, M_BRG_Organ (same parameter names as HUMANASSET's M_BRH_*,
# so GORE's MIDs work unchanged); switch = gore.json materials.flesh / bone / organ.
# Re-uses the helper functions of build_blood_content.py (exec'd with nothing selected).
import os
os.environ["BRB_ONLY"] = "__none__"
src = open("C:/Users/confido_employee/ue_scripts/blood/build_blood_content.py").read()
g = {"__name__": "brb_helpers"}
exec(compile(src, "build_blood_content.py", "exec"), g)
unreal = g["unreal"]; MEL = g["MEL"]; eal = g["eal"]; AT = g["AT"]; MP = g["MP"]; CMOT = g["CMOT"]
E, scalar, vec, custom, conn, setp, L = g["E"], g["scalar"], g["vec"], g["custom"], g["conn"], g["setp"], g["L"]
MATDIR = "/Game/BRHuman/Blood"   # new assets beside the old (locked by other agents' games); switch = gore.json materials.flesh / bone / organ
g["DIR"] = MATDIR
SAVED = []

NOISE = r"""
struct FBRG
{
    float h3(float3 p) { p = frac(p * 0.3183099 + 0.1); p *= 17.0; return frac(p.x * p.y * p.z * (p.x + p.y + p.z)); }
    float3 h33(float3 p) { return float3(h3(p), h3(p + 19.1), h3(p + 41.7)); }
    float vn(float3 x) { float3 i = floor(x), f = frac(x); f = f * f * (3 - 2 * f);
        return lerp(lerp(lerp(h3(i), h3(i + float3(1,0,0)), f.x), lerp(h3(i + float3(0,1,0)), h3(i + float3(1,1,0)), f.x), f.y),
                    lerp(lerp(h3(i + float3(0,0,1)), h3(i + float3(1,0,1)), f.x), lerp(h3(i + float3(0,1,1)), h3(i + float3(1,1,1)), f.x), f.y), f.z); }
    float fbm(float3 p) { return vn(p) * 0.55 + vn(p * 2.1 + 7.7) * 0.3 + vn(p * 4.7 + 3.1) * 0.15; }
    // 3D cellular: x = F1, y = F2 - F1 (thin ridges between cells), z = cell id
    float3 vor(float3 p) { float3 i = floor(p), f = frac(p); float d1 = 9, d2 = 9, id = 0;
        for (int z = -1; z <= 1; z++) for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) { float3 g = float3(x, y, z); float3 o = h33(i + g);
            float dd = length(g + o - f); if (dd < d1) { d2 = d1; d1 = dd; id = h3(i + g + 5.5); } else if (dd < d2) d2 = dd; }
        return float3(d1, d2 - d1, id); }
    // cap relief: muscle fascicle bulges + fibre grain
    float cap_h(float2 u) { return 0.55 * fbm(float3(u * 30.0, 2.0)) + 0.35 * smoothstep(0.0, 0.35, vor(float3(u * 26.0, 0.5)).y) + 0.1 * vn(float3(u * float2(230.0, 60.0), 3.3)); }
};
FBRG F;
"""

FLESH = r"""
""" + NOISE + r"""
float3 p = LocalPos * Scale;
// W5 BLOODFX: a torn limb / skull cut face is a wet, bloody tissue section, not a flat painted disc.
// layers by depth from the skin (vertex colour R x MaxDepth, or the Depth parameter): dermis -> yellow lobular fat -> muscle,
// with RAGGED boundaries (noise-displaced depth: torn, not planar), muscle as fascicles (cellular bundles) separated by pale
// perimysium, striated along the limb axis (local z), a coat of dark blood that pools in the creases and a wet gloss.
float n1 = F.fbm(p * 1.3);
float n2 = F.fbm(p * 5.0 + 11.0);
float depth = max(Depth, VC.r * MaxDepth * UseVC) + (n1 - 0.5) * 0.9 * (0.5 + 0.5 * saturate(Depth + VC.r * UseVC * 4.0));
// skin band: pale dermis with a ragged, slightly everted edge
float3 skin = lerp(float3(0.52, 0.30, 0.25), float3(0.66, 0.44, 0.37), n2);
// subcutaneous fat: lobules separated by thin pink septa
float3 vf = F.vor(p * 1.7);
float3 fat = lerp(float3(0.82, 0.64, 0.28), float3(0.94, 0.82, 0.50), vf.z) * lerp(0.78, 1.0, smoothstep(0.0, 0.12, vf.y));
fat = lerp(fat, float3(0.55, 0.22, 0.18), (1.0 - smoothstep(0.0, 0.07, vf.y)) * 0.6);
// muscle: fascicles (cells ~ 1 cm) with a striation along z, darker in the seams, a few paler fibres
float3 vm = F.vor(p * 0.8 + float3(0, 0, n1 * 0.6));
float stri = 0.5 + 0.5 * sin(p.z * 22.0 + F.vn(p * float3(3.0, 3.0, 0.7)) * 5.0);
float3 mus = lerp(float3(0.26, 0.020, 0.022), float3(0.46, 0.07, 0.06), saturate(stri * 0.6 + vm.z * 0.5));
mus = lerp(mus, float3(0.55, 0.30, 0.26), (1.0 - smoothstep(0.0, 0.05, vm.y)) * 0.55);   // perimysium
float skinW = 1.0 - smoothstep(SkinCm * 0.8, SkinCm * 1.2, depth);
float fatW = (1.0 - smoothstep(SkinCm + FatCm * 0.8, SkinCm + FatCm * 1.2, depth)) * (1.0 - skinW);
float3 c = lerp(lerp(mus, fat, fatW), skin, skinW);
// blood coat: fresh traumatic surfaces are wet with blood, darkest and glossiest where it pools (noise pockets); thin elsewhere
float pool = smoothstep(0.42, 0.72, F.fbm(p * 2.3 + 3.0));
float tau = 0.6 + 4.5 * pool;
float3 T = exp(-float3(0.30, 2.5, 3.0) * tau);
float3 blood = T * T * 0.85 + float3(0.004, 0.001, 0.0008);
c = lerp(c, c * T * 1.1 + blood * 0.35, 0.55 * (1.0 - skinW * 0.6));
c = lerp(c, blood, pool * 0.85 * (1.0 - skinW));
Roughness = lerp(lerp(0.26, 0.16, 1.0 - fatW), 0.07, pool);
return c;
"""

BONE = r"""
""" + NOISE + r"""
float3 p = LocalPos * Scale;
// W5 BLOODFX: bone cut surface. Cortical bone is dense off-white with fine osteon grain; the broken inner face shows cancellous
// bone: a honeycomb of trabeculae with red-yellow marrow in the pores (vertex colour G = marrow), splinter-pale edges, and
// blood smeared / pooled into the pores.
float marrow = VC.g * UseVC;
float n1 = F.fbm(p * 4.0);
float3 vb = F.vor(p * 6.0 + n1 * 0.8);
float trab = smoothstep(0.04, 0.22, vb.y);                 // 1 on the cell centres (pores), 0 on the struts
float3 cort = lerp(float3(0.80, 0.74, 0.62), float3(0.92, 0.88, 0.78), F.fbm(p * 14.0)) * (0.92 + 0.08 * sin(p.z * 40.0 + n1 * 6.0));
float3 strut = lerp(float3(0.80, 0.73, 0.60), float3(0.93, 0.89, 0.80), n1);
float3 pore = lerp(float3(0.42, 0.07, 0.05), float3(0.72, 0.46, 0.20), vb.z * 0.8);
float3 mar = lerp(strut, pore, trab);
float3 c = lerp(cort, mar, marrow);
float bl = saturate(0.25 + 0.7 * F.fbm(p * 2.2 + 8.0) + 0.5 * trab * marrow - 0.35);
float3 T = exp(-float3(0.30, 2.5, 3.0) * (0.8 + 3.0 * bl));
c = lerp(c, c * T * 1.1 + float3(0.003, 0.0008, 0.0006), 0.5 * bl);
Roughness = lerp(0.5, 0.2, marrow) * (1.0 - 0.45 * bl);
return c;
"""

ORGAN = r"""
""" + NOISE + r"""
float3 p = LocalPos * Scale;
// W5 BLOODFX: moist organ / brain tissue: gyral folds (ridged noise), lighter grey-pink surface with darker blood-filled sulci and
// a tight wet gloss; OrganColor sets the hue (brain: pale pink-grey; liver / lung: deeper red).
float f1 = F.fbm(p * 1.6);
float ridge = 1.0 - abs(2.0 * F.fbm(p * 3.4 + f1 * 1.5) - 1.0);
float fold = smoothstep(0.55, 0.95, ridge);
float3 v = F.vor(p * 2.6);
float3 base = OrganCol * lerp(0.62, 1.12, fold) * (0.85 + 0.3 * f1);
// capillary mottling + small haemorrhages
float spot = smoothstep(0.72, 0.9, F.fbm(p * 7.0 + 4.0));
float3 T = exp(-float3(0.30, 2.5, 3.0) * (1.0 + 3.0 * spot));
base = lerp(base, base * T * 1.2 + float3(0.01, 0.002, 0.002), spot * 0.7);
base = lerp(base, base * float3(0.55, 0.30, 0.30), (1.0 - smoothstep(0.0, 0.1, v.y)) * 0.5);   // blood-filled sulci
Roughness = lerp(0.10, 0.2, fold);
return base;
"""


def rebuild(name, code, extra_scalars, vec_params):
    p = MATDIR + "/" + name
    m = eal.load_asset(p) if eal.does_asset_exist(p) else AT.create_asset(name, MATDIR, unreal.Material, unreal.MaterialFactoryNew())
    setp(m, "used_with_skeletal_mesh", True)
    setp(m, "used_with_static_lighting", False)
    setp(m, "used_with_geometry_collections", True)
    MEL.delete_all_material_expressions(m)
    lp = E(m, unreal.MaterialExpressionLocalPosition, -1200, 0)
    vc = E(m, unreal.MaterialExpressionVertexColor, -1200, 200)
    sc = scalar(m, "Scale", 0.5, -1200, -200)
    uvc_ = scalar(m, "UseVertexColor", 1.0, -1200, -300)
    ins = [("LocalPos", (lp, "")), ("VC", (vc, "")), ("Scale", (sc, "")), ("UseVC", (uvc_, ""))]
    for i, (pn, dv) in enumerate(extra_scalars):
        ins.append((pn, (scalar(m, pn, dv, -1200, 400 + i * 100), "")))
    for i, (pn, dv) in enumerate(vec_params):
        ins.append((pn, (vec(m, pn, dv, -1200, 400 + i * 100), "")))
    c = custom(m, code, ins, CMOT.CMOT_FLOAT3, [("Roughness", CMOT.CMOT_FLOAT1)], -600, 0, name)
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "Roughness", MP.MP_ROUGHNESS)
    MEL.recompile_material(m)
    try:
        st = MEL.get_statistics(m)
        L("BRB stats %s: ps %d instr" % (name, st.num_pixel_shader_instructions))
    except Exception as ex:
        L("BRB stats %s: %s" % (name, ex))
    eal.save_asset(p, only_if_is_dirty=False)
    SAVED.append(p)


# the node-input names must match the HLSL names: Depth, MaxDepth, SkinCm, FatCm (flesh), OrganCol (organ; parameter "OrganColor")
only = os.environ.get("BRG_ONLY", "")
if not only or "flesh" in only:
    rebuild("M_BRG_Flesh", FLESH, [("Depth", 0.0), ("MaxDepth", 6.0), ("SkinCm", 0.25), ("FatCm", 1.0)], [])
if not only or "bone" in only:
    rebuild("M_BRG_Bone", BONE, [], [])
if not only or "organ" in only:
    # the vector parameter keeps its name OrganColor but feeds the node input OrganCol
    p = MATDIR + "/M_BRG_Organ"
    m = eal.load_asset(p) if eal.does_asset_exist(p) else AT.create_asset("M_BRG_Organ", MATDIR, unreal.Material, unreal.MaterialFactoryNew())
    setp(m, "used_with_skeletal_mesh", True)
    setp(m, "used_with_static_lighting", False)
    setp(m, "used_with_geometry_collections", True)
    MEL.delete_all_material_expressions(m)
    lp = E(m, unreal.MaterialExpressionLocalPosition, -1200, 0)
    vc = E(m, unreal.MaterialExpressionVertexColor, -1200, 200)
    sc = scalar(m, "Scale", 0.5, -1200, -200)
    uvc_ = scalar(m, "UseVertexColor", 1.0, -1200, -300)
    oc = vec(m, "OrganColor", (0.45, 0.12, 0.1, 1), -1200, 400)
    c = custom(m, ORGAN, [("LocalPos", (lp, "")), ("VC", (vc, "")), ("Scale", (sc, "")), ("UseVC", (uvc_, "")), ("OrganCol", (oc, ""))],
               CMOT.CMOT_FLOAT3, [("Roughness", CMOT.CMOT_FLOAT1)], -600, 0, "M_BRG_Organ")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "Roughness", MP.MP_ROUGHNESS)
    MEL.recompile_material(m)
    eal.save_asset(p, only_if_is_dirty=False)
    SAVED.append(p)

CAP = r"""
""" + NOISE + r"""
float2 uv = UV;
// W5 BLOODFX: procedural cap master. HUMANASSET's per-joint cross-section texture (bone / marrow / muscle / fat / skin / vessels) is
// sampled through a DOMAIN WARP (noise-displaced UVs: the layer boundaries become ragged and torn, no concentric rings), coated
// with blood that pools in the hollows of a procedural relief (fascicle bulges + fibre grain) that drives the normal.
float2 q = uv * 16.0;
float2 w1 = float2(F.vn(float3(q, 1.7)), F.vn(float3(q, 8.3))) - 0.5;
float2 q2 = uv * 52.0;
float2 w2 = float2(F.vn(float3(q2, 4.1)), F.vn(float3(q2, 2.9))) - 0.5;
float2 uvw = uv + w1 * 0.034 + w2 * 0.010;
float4 s = Cap.Sample(CapSampler, uvw);
float3 c = s.rgb * Tint;
float grain = F.fbm(float3(uvw * 70.0, 6.1));
c *= 0.74 + 0.5 * grain;
float h0 = F.cap_h(uv);
float coat = saturate(BloodAll * 2.2 + 0.25);
float hollow = 1.0 - h0;
float pool = smoothstep(0.50, 0.80, hollow + (F.fbm(float3(uv * 9.0, 7.7)) - 0.5) * 0.5) * coat;
float tau = 0.6 + 4.5 * pool;
float3 T = exp(-float3(0.30, 2.5, 3.0) * tau);
float3 blood = T * T * 0.85 + float3(0.004, 0.001, 0.0008);
c = lerp(c, c * T * 1.05 + blood * 0.25, coat * 0.55);
c = lerp(c, blood, pool * 0.9);
Roughness = lerp(Rough, 0.06, saturate(Wet * 0.7 + pool)) * (0.85 + 0.3 * grain);
float e = 0.003;
float2 g = float2(F.cap_h(uv + float2(e, 0)) - h0, F.cap_h(uv + float2(0, e)) - h0) / e * 0.014 * (1.0 - 0.6 * pool);
float2 nxy = (CapN.Sample(CapNSampler, uvw).xy * 2.0 - 1.0) * NStr;
Normal = normalize(float3(nxy + g, sqrt(saturate(1.0 - dot(nxy, nxy)))));
return c;
"""

def build_cap():
    p = MATDIR + "/M_BRG_Cap"
    m = eal.load_asset(p) if eal.does_asset_exist(p) else AT.create_asset("M_BRG_Cap", MATDIR, unreal.Material, unreal.MaterialFactoryNew())
    setp(m, "used_with_skeletal_mesh", True)
    MEL.delete_all_material_expressions(m)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1400, 0)
    ct = g["texobj"](m, "CapTex", "/Game/BRHuman/Textures/Shared/T_BRH_DefaultGrey_C", -1400, 100)
    cn = g["texobj"](m, "CapNormalTex", "/Game/BRHuman/Textures/Shared/T_BRH_FlatNormal_N", -1400, 200, True)
    ins = [("UV", (uv, "")), ("Cap", (ct, "")), ("CapN", (cn, "")), ("Tint", (vec(m, "Tint", (1, 1, 1, 1), -1400, 300), "")),
           ("Rough", (scalar(m, "Roughness", 0.35, -1400, 400), "")), ("NStr", (scalar(m, "NormalStrength", 1.0, -1400, 460), "")),
           ("BloodAll", (scalar(m, "BloodAll", 0.0, -1400, 520), "")), ("Wet", (scalar(m, "Wetness", 0.6, -1400, 580), ""))]
    c = custom(m, CAP, ins, CMOT.CMOT_FLOAT3, [("Roughness", CMOT.CMOT_FLOAT1), ("Normal", CMOT.CMOT_FLOAT3)], -600, 0, "M_BRG_Cap")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "Roughness", MP.MP_ROUGHNESS)
    conn(c, "Normal", MP.MP_NORMAL)
    MEL.recompile_material(m)
    eal.save_asset(p, only_if_is_dirty=False)
    SAVED.append(p)

if not only or "cap" in only:
    build_cap()

L("BRB gore DONE (%s)" % ", ".join(SAVED))
