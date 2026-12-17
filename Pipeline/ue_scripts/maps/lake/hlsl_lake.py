# W14 LAKE: rewrite the Range_Main-specific constants of the BRTerrain landscape material's Custom nodes for Campaign_Lake.
# The shared shader (terrain.gdshader port + VEG2 + ENV2 + BRTerrain dig mask) bakes Range_Main's frames as literals:
# splat near/mid/far rects, canopy / ENV2 near rect, worn foot paths, the service track, the parking, the "landscape grass
# only on the near landscape" rect and the dig-mask texel frames. Everything else (look, POM, wind, grass weights) is kept.
# Godot frame used by the shader: p0 = (UE Y, -UE X) metres.   Pure Python (used by the UE script and the offline test).
import json, os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import layout as Lo


def gframe(fr):
    """world rect (x0, y0, sx, sy) metres -> godot origin (gx0, gz0), size (gsx, gsz)"""
    x0, y0, sx, sy = fr
    return (y0, -(x0 + sx)), (sy, sx)


def f(v):
    return "%.1f" % v


def g(pt):
    return (pt[1], -pt[0])


def _sub(code, old, new, count_min=1, regex=False):
    n = len(re.findall(old, code)) if regex else code.count(old)
    if n < count_min:
        raise RuntimeError("lakeify: pattern not found (%d < %d): %r" % (n, count_min, old[:80]))
    return (re.sub(old, new, code) if regex else code.replace(old, new)), n


PATHS = [((352, 92), (414, 104), 0.6), ((420, 110), (515, 160), 0.5), ((340, 97), (338, 74), 0.7),
         ((355, -82), (342, -30), 0.6), ((186, 53), (205, 85), 0.5)]


def lakeify(code, kind, meta=None):
    """kind: main | grass | disp | dig.  Returns (new code, log lines)."""
    log = []
    (nx, nz), (nsx, nsz) = gframe(Lo.SPLAT_NEAR)
    (mx, mz), (msx, msz) = gframe(Lo.SPLAT_MID)
    (fx, fz), (fsx, fsz) = gframe(Lo.SPLAT_FAR)
    assert nsx == 256.0 and nsz == 256.0, "near splat size must stay 256 m (the shader divides by 256.0)"
    reps = []
    if kind in ("main", "grass", "disp"):
        reps.append(("float2(-128.0, -232.0)", "float2(%s, %s)" % (f(nx), f(nz))))
    if kind in ("main", "grass"):
        reps.append(("float2(-1024.0, -2304.0)", "float2(%s, %s)" % (f(mx), f(mz))))
        reps.append(("float2(2048.0, 2560.0)", "float2(%s, %s)" % (f(msx), f(msz))))
        reps.append(("float2(-4096.0, -6144.0)", "float2(%s, %s)" % (f(fx), f(fz))))
    if kind == "main":
        reps.append(("/ float2(8192.0, 8192.0)", "/ float2(%s, %s)" % (f(fsx), f(fsz))))
    if kind == "grass":
        reps.append(("float2(-4096.0, -6144.0)) / 8192.0", "float2(%s, %s)) / float2(%s, %s)" % (f(fx), f(fz), f(fsx), f(fsz))))
    for old, new in reps:
        if old == "float2(-4096.0, -6144.0)" and kind == "grass":
            continue
        code, n = _sub(code, old, new)
        log.append("%s: %d x %s" % (kind, n, old))
    if kind in ("main", "grass"):
        pts = ", ".join("float4(%s, %s, %s, %s)" % (f(g(a)[0]), f(g(a)[1]), f(g(b)[0]), f(g(b)[1])) for a, b, w in PATHS)
        code, n = _sub(code, r"const float4 PATHS\[5\] = \{[^;]*\};", "const float4 PATHS[5] = {%s};" % pts, regex=True)
        code, n2 = _sub(code, r"const float PATH_W\[5\] = \{[^;]*\};", "const float PATH_W[5] = {%s};" % ", ".join(f(w) if w >= 0.1 else "0.1" for a, b, w in PATHS).replace(".0,", ".0,"), regex=True)
        log.append("%s: paths %d %d" % (kind, n, n2))
    if kind == "grass":
        x0, y0 = Lo.NEAR["origin"]; ext = (Lo.NEAR["size"] - 1) * Lo.NEAR["quad"]
        gx0, gx1 = y0 + 0.5, y0 + ext - 0.5
        gz0, gz1 = -(x0 + ext) + 0.5, -x0 - 0.5
        code, n = _sub(code, r"bool in_near = [^;]*;", "bool in_near = p0.x > %s && p0.x < %s && p0.y > %s && p0.y < %s;" % (f(gx0), f(gx1), f(gz0), f(gz1)), regex=True)
        log.append("grass: in_near %d" % n)
    if kind == "main":
        tr = list(Lo.FARM_TRACK) + [(496.0, 143.5)]
        assert len(tr) == 9
        code, n = _sub(code, r"const float2 TRACK\[9\] = \{[^;]*\};",
                       "const float2 TRACK[9] = {%s};" % ", ".join("float2(%s, %s)" % (f(g(p)[0]), f(g(p)[1])) for p in tr), regex=True)
        xs = [g(p)[0] for p in tr]; zs = [g(p)[1] for p in tr]
        code, n2 = _sub(code, "if (p0.x > 10.0 && p0.x < 60.0 && p0.y < 12.0)",
                        "if (p0.x > %s && p0.x < %s && p0.y > %s && p0.y < %s)" % (f(min(xs) - 3), f(max(xs) + 3), f(min(zs) - 3), f(max(zs) + 3)))
        cx0, cx1, cy0, cy1 = Lo.CAR_PARK
        code, n3 = _sub(code, r"const float4 PARKING = float4\([^)]*\);", "const float4 PARKING = float4(%s, %s, %s, %s);" % (f(cy0), f(-cx1), f(cy1), f(-cx0)), regex=True)
        # layer 7 = beach sand (Lake texture arrays) instead of mud: clean sand where s2.g says so, no damp from s2.g,
        # puddles only where s2.b is high (wet sand band), shallow sand ripples for the POM
        code, n4 = _sub(code, "float mud = saturate(s2.g * (0.75 + 0.5 * (nb - 0.5))) * (road + dirt);",
                        "float mud = saturate(s2.g * (1.0 + 0.25 * (nb - 0.5))) * saturate(road + dirt);   // W14 LAKE: layer 7 = beach sand")
        code, n5 = _sub(code, "float damp = saturate(max(s2.g * 0.6, s2.b) * 0.8) * soilk;", "float damp = saturate(s2.b * 1.3) * soilk;   // W14 LAKE")
        code, n6 = _sub(code, "float level = s2.b * 0.55 - 0.05;", "float level = s2.b * 0.55 - 0.32;   // W14 LAKE: no puddles on the wet sand")
        code, n7 = _sub(code, "const float POM_D[8] = {0.0, 0.0, 0.035, 0.022, 0.025, 0.0, 0.03, 0.035};",
                        "const float POM_D[8] = {0.0, 0.0, 0.035, 0.022, 0.025, 0.0, 0.03, 0.012};")
        log.append("main: track %d %d parking %d sand %d %d %d %d" % (n, n2, n3, n4, n5, n6, n7))
    if kind == "dig":
        m = meta["mask"]
        nxp, nyp, nq, nw, nh = m["near"]; fxp, fyp, fq, fw, fh = m["far"]
        code, n = _sub(code, r"const float3 NearP = float3\([^)]*\);", "const float3 NearP = float3(%s, %s, %s);" % (f(nxp), f(nyp), f(nq)), regex=True)
        code, n2 = _sub(code, r"const float4 NearS = float4\([^;]*\);", "const float4 NearS = float4(%d.0, %d.0, 1.0 / %d.0, 1.0 / %d.0);" % (nw, nh, nw, nh), regex=True)
        code, n3 = _sub(code, r"const float3 FarP = float3\([^)]*\);", "const float3 FarP = float3(%s, %s, %s);" % (f(fxp), f(fyp), f(fq)), regex=True)
        code, n4 = _sub(code, r"const float4 FarS = float4\([^;]*\);", "const float4 FarS = float4(%d.0, %d.0, 1.0 / %d.0, 1.0 / %d.0);" % (fw, fh, fw, fh), regex=True)
        log.append("dig: %d %d %d %d" % (n, n2, n3, n4))
    return "// W14 LAKE: Campaign_Lake frames (ue_scripts/maps/lake/hlsl_lake.py)\n" + code, log


def kind_of(desc):
    return {"RangeTerrain (terrain.gdshader port)": "main", "BR grass weights": "grass", "ENV2 displacement": "disp",
            "BRTerrain dig mask": "dig"}.get(desc)


if __name__ == "__main__":   # offline test against the probe dump
    meta = json.load(open(os.path.join(HERE, "data", "meta.json")))
    P = os.path.join(HERE, "probe")
    for fn, kind in (("custom_M_BRTerrain_Landscape_0.hlsl", "main"), ("custom_M_BRTerrain_Landscape_25.hlsl", "grass"),
                     ("custom_M_BRTerrain_Landscape_32.hlsl", "disp"), ("custom_M_BRTerrain_Landscape_36.hlsl", "dig")):
        c, log = lakeify(open(os.path.join(P, fn)).read(), kind, meta)
        open(os.path.join(P, "lake_" + fn), "w").write(c)
        print(fn, log)
