# W14 ACADEMY: re-frame the Range_Main-specific constants of the BRTerrain landscape material's Custom nodes for Campaign_Academy
# (copy of LAKE's ue_scripts/maps/lake/hlsl_lake.py per the 14:10 contract amendment; LAKE's beach-sand edits dropped).
# Campaign_Academy keeps Range_Main's splat / near / dig-mask frames on purpose (near landscape = Range_Main's near frame,
# far mask centre farCenterM [1100, 0] -> the same FarP), so those substitutions are identities; what changes are the worn foot
# paths, the service track (-> the UKD track) and the parking (-> the range park behind the shed).
# Godot frame used by the shader: p0 = (UE Y, -UE X) metres.   Pure Python.
import os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import layout as LY


def f(v):
    return "%.1f" % v


def g(pt):
    return (pt[1], -pt[0])


def _sub(code, old, new, count_min=1, regex=False):
    n = len(re.findall(old, code)) if regex else code.count(old)
    if n < count_min:
        raise RuntimeError("academify: pattern not found (%d < %d): %r" % (n, count_min, old[:80]))
    return (re.sub(old, new, code) if regex else code.replace(old, new)), n


# worn foot paths (world metres): KD walk to 100 / 200, shed back -> range park, tower stair -> shed end, shed -> UKD track
PATHS = [((1.5, -15.6), (97.0, -15.6), 0.6), ((103.0, -15.6), (196.0, -15.6), 0.45), ((-6.6, -12.0), (-19.0, -14.5), 0.8),
         ((-15.0, 21.1), (-6.6, 16.8), 0.7), ((-6.6, 16.8), (-14.0, 26.0), 0.6)]
PARK = (-26.0, 14.0 - 46.0, -14.0, -6.0)       # range park x0, y0, x1, y1 (world m)


def _track9():
    pts = [p for r in LY.ROADS if r["name"] == "ukd_track" for p in r["pts"]]
    # resample the polyline to 9 points
    L = [0.0]
    for a, b in zip(pts[:-1], pts[1:]):
        L.append(L[-1] + ((b[0] - a[0]) ** 2 + (b[1] - a[1]) ** 2) ** 0.5)
    out = []
    for k in range(9):
        s = L[-1] * k / 8.0
        i = max(j for j in range(len(L) - 1) if L[j] <= s + 1e-9) if s < L[-1] else len(L) - 2
        t = (s - L[i]) / max(1e-9, L[i + 1] - L[i])
        out.append((pts[i][0] + (pts[i + 1][0] - pts[i][0]) * t, pts[i][1] + (pts[i + 1][1] - pts[i][1]) * t))
    return out


def academify(code, kind, meta=None):
    """kind: main | grass | disp | dig.  Returns (new code, log lines)."""
    log = []
    if kind in ("main", "grass"):
        pts = ", ".join("float4(%s, %s, %s, %s)" % (f(g(a)[0]), f(g(a)[1]), f(g(b)[0]), f(g(b)[1])) for a, b, w in PATHS)
        code, n = _sub(code, r"const float4 PATHS\[5\] = \{[^;]*\};", "const float4 PATHS[5] = {%s};" % pts, regex=True)
        code, n2 = _sub(code, r"const float PATH_W\[5\] = \{[^;]*\};", "const float PATH_W[5] = {%s};" % ", ".join(f(w) for a, b, w in PATHS), regex=True)
        log.append("%s: paths %d %d" % (kind, n, n2))
    if kind == "main":
        tr = _track9()
        code, n = _sub(code, r"const float2 TRACK\[9\] = \{[^;]*\};",
                       "const float2 TRACK[9] = {%s};" % ", ".join("float2(%s, %s)" % (f(g(p)[0]), f(g(p)[1])) for p in tr), regex=True)
        xs = [g(p)[0] for p in tr]; zs = [g(p)[1] for p in tr]
        code, n2 = _sub(code, "if (p0.x > 10.0 && p0.x < 60.0 && p0.y < 12.0)",
                        "if (p0.x > %s && p0.x < %s && p0.y > %s && p0.y < %s)" % (f(min(xs) - 3), f(max(xs) + 3), f(min(zs) - 3), f(max(zs) + 3)))
        x0, y0, x1, y1 = PARK
        code, n3 = _sub(code, r"const float4 PARKING = float4\([^)]*\);", "const float4 PARKING = float4(%s, %s, %s, %s);" % (f(y0), f(-x1), f(y1), f(-x0)), regex=True)
        log.append("main: track %d %d parking %d" % (n, n2, n3))
    if kind == "dig" and meta:
        m = meta["mask"]
        nxp, nyp, nq, nw, nh = m["near"]; fxp, fyp, fq, fw, fh = m["far"]
        code, n = _sub(code, r"const float3 NearP = float3\([^)]*\);", "const float3 NearP = float3(%s, %s, %s);" % (f(nxp), f(nyp), f(nq)), regex=True)
        code, n2 = _sub(code, r"const float4 NearS = float4\([^;]*\);", "const float4 NearS = float4(%d.0, %d.0, 1.0 / %d.0, 1.0 / %d.0);" % (nw, nh, nw, nh), regex=True)
        code, n3 = _sub(code, r"const float3 FarP = float3\([^)]*\);", "const float3 FarP = float3(%s, %s, %s);" % (f(fxp), f(fyp), f(fq)), regex=True)
        code, n4 = _sub(code, r"const float4 FarS = float4\([^;]*\);", "const float4 FarS = float4(%d.0, %d.0, 1.0 / %d.0, 1.0 / %d.0);" % (fw, fh, fw, fh), regex=True)
        log.append("dig: %d %d %d %d" % (n, n2, n3, n4))
    return "// W14 ACADEMY: Campaign_Academy frames (ue_scripts/maps/academy/hlsl_academy.py)\n" + code, log


def kind_of(desc):
    return {"RangeTerrain (terrain.gdshader port)": "main", "BR grass weights": "grass", "ENV2 displacement": "disp",
            "BRTerrain dig mask": "dig"}.get(desc)


def mask_meta():
    """dig-mask frames (same formula as UBRTerrainDigSubsystem::EnsureScanned): near = the near landscape's quads, far = 1536 x 1024
    texels of the far landscape centred on farCenterM"""
    import math
    N, F = LY.NEAR, LY.FAR
    nx, ny, nq = N["x0"] * 100.0, N["y0"] * 100.0, N["quad"] * 100.0
    fx, fy, fq = F["x0"] * 100.0, F["y0"] * 100.0, F["quad"] * 100.0
    fox = math.floor((LY.FAR_CENTER_M[0] * 100.0 - fx) / fq) - 1536 // 2
    foy = math.floor((LY.FAR_CENTER_M[1] * 100.0 - fy) / fq) - 1024 // 2
    return {"mask": {"near": [nx, ny, nq, 1016, 1016], "far": [fx + fox * fq, fy + foy * fq, fq, 1536, 1024]}}


if __name__ == "__main__":
    print(mask_meta(), _track9())
    P = "/mnt/c/Users/confido_employee/ue_scripts/maps/lake/probe/"
    for fn, kind in (("custom_M_BRTerrain_Landscape_0.hlsl", "main"), ("custom_M_BRTerrain_Landscape_25.hlsl", "grass"),
                     ("custom_M_BRTerrain_Landscape_36.hlsl", "dig")):
        c, log = academify(open(P + fn).read(), kind, mask_meta())
        print(fn, log)
