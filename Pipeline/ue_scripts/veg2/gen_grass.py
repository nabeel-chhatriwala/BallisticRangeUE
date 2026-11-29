"""Procedural grass clump meshes -> glTF (Y-up, metres) for UE import (VEG2).
   ~/ai-video/venv/bin/python -I gen_grass.py  -> ue_scripts/veg2/meshes/grass_*.gltf
Blades: curved tapered strips (segments quads + tip tri). Vertex colour: R = height fraction along blade (0 base .. 1 tip),
G = per-blade random, B = per-clump-position radial (0 centre .. 1 rim), A = 1. Normals bent toward up (soft lawn shading)."""
import base64, json, math, os, struct
import numpy as np

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "meshes")
os.makedirs(OUT, exist_ok=True)


def clump(seed, n_blades, radius, h_rng, w_rng, lean_rng, segs, up_bend=0.55, droop=0.0):
    rng = np.random.default_rng(seed)
    P, N, C, UV, I = [], [], [], [], []
    for b in range(n_blades):
        r = radius * math.sqrt(rng.random())
        a = rng.random() * 2 * math.pi
        base = np.array([r * math.cos(a), 0.0, r * math.sin(a)])
        h = h_rng[0] + (h_rng[1] - h_rng[0]) * rng.random() ** 1.7
        w = rng.uniform(*w_rng)
        yaw = rng.random() * 2 * math.pi                     # blade facing
        lean_dir = a + rng.normal(0, 0.6)                    # lean outward-ish
        lean = rng.uniform(*lean_rng)
        dl = np.array([math.cos(lean_dir), 0.0, math.sin(lean_dir)])
        side = np.array([math.cos(yaw), 0.0, math.sin(yaw)])
        g = rng.random()
        rad = r / max(radius, 1e-6)
        v0 = len(P)
        pts = []
        for s in range(segs + 1):
            t = s / segs
            # quadratic bend: horizontal offset grows with t^2 (lean) + droop at tip
            off = dl * (lean * h * t * t) + dl * droop * h * t ** 3
            y = h * t * (1.0 - 0.35 * lean * t) - droop * h * t ** 3 * 0.6
            pts.append(base + off + np.array([0.0, y, 0.0]))
        for s in range(segs + 1):
            t = s / segs
            p = pts[s]
            tang = pts[min(s + 1, segs)] - pts[max(s - 1, 0)]
            tang /= np.linalg.norm(tang) + 1e-9
            nrm = np.cross(side, tang)
            nrm /= np.linalg.norm(nrm) + 1e-9
            if nrm[1] < 0:
                nrm = -nrm
            nrm = nrm * (1 - up_bend) + np.array([0, 1.0, 0]) * up_bend
            nrm /= np.linalg.norm(nrm)
            hw = 0.5 * w * (1.0 - t) ** 0.8 if s < segs else 0.0
            if s < segs:
                for k, sgn in enumerate((-1.0, 1.0)):
                    P.append(p + side * hw * sgn); N.append(nrm); C.append((t, g, rad, 1.0)); UV.append((k, 1.0 - t))
            else:
                P.append(p); N.append(nrm); C.append((1.0, g, rad, 1.0)); UV.append((0.5, 0.0))
        for s in range(segs):
            a0 = v0 + 2 * s
            if s < segs - 1:
                I += [a0, a0 + 2, a0 + 1, a0 + 1, a0 + 2, a0 + 3]
            else:
                I += [a0, a0 + 2, a0 + 1]
    return (np.array(P, np.float32), np.array(N, np.float32), np.array(C, np.float32), np.array(UV, np.float32), np.array(I, np.uint32))


def write_gltf(path, name, P, N, C, UV, I):
    blobs = [P.tobytes(), N.tobytes(), C.tobytes(), UV.tobytes(), I.tobytes()]
    offs = np.cumsum([0] + [len(b) for b in blobs])[:-1]
    buf = b"".join(blobs)
    views = [{"buffer": 0, "byteOffset": int(o), "byteLength": len(b), **({"target": 34962} if i < 4 else {"target": 34963})}
             for i, (o, b) in enumerate(zip(offs, blobs))]
    accs = [
        {"bufferView": 0, "componentType": 5126, "count": len(P), "type": "VEC3", "min": P.min(0).tolist(), "max": P.max(0).tolist()},
        {"bufferView": 1, "componentType": 5126, "count": len(N), "type": "VEC3"},
        {"bufferView": 2, "componentType": 5126, "count": len(C), "type": "VEC4"},
        {"bufferView": 3, "componentType": 5126, "count": len(UV), "type": "VEC2"},
        {"bufferView": 4, "componentType": 5125, "count": len(I), "type": "SCALAR"},
    ]
    g = {"asset": {"version": "2.0", "generator": "veg2 gen_grass"},
         "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": name}],
         "materials": [{"name": "grass", "doubleSided": True, "pbrMetallicRoughness": {"baseColorFactor": [0.2, 0.3, 0.1, 1], "metallicFactor": 0, "roughnessFactor": 0.8}}],
         "meshes": [{"name": name, "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "COLOR_0": 2, "TEXCOORD_0": 3}, "indices": 4, "material": 0}]}],
         "buffers": [{"byteLength": len(buf), "uri": "data:application/octet-stream;base64," + base64.b64encode(buf).decode()}],
         "bufferViews": views, "accessors": accs}
    json.dump(g, open(path, "w"))
    print(path, "verts", len(P), "tris", len(I) // 3)


VARIANTS = {
    # name: (seed, blades, radius m, height rng, width rng, lean rng, segs, droop)
    "grass_lawn_a": (11, 26, 0.09, (0.035, 0.11), (0.004, 0.007), (0.05, 0.4), 2, 0.0),
    "grass_lawn_b": (12, 32, 0.11, (0.04, 0.14), (0.004, 0.008), (0.1, 0.5), 2, 0.05),
    "grass_meadow_a": (21, 44, 0.15, (0.12, 0.55), (0.007, 0.013), (0.1, 0.5), 3, 0.18),
    "grass_meadow_b": (22, 52, 0.19, (0.15, 0.72), (0.007, 0.014), (0.15, 0.6), 4, 0.28),
    "grass_tuft_weed": (31, 26, 0.11, (0.08, 0.32), (0.006, 0.012), (0.2, 0.65), 3, 0.25),
}
for nm, (seed, nb, rad, hr, wr, lr, sg, dr) in VARIANTS.items():
    P, N, C, UV, I = clump(seed, nb, rad, hr, wr, lr, sg, droop=dr)
    write_gltf(os.path.join(OUT, nm + ".gltf"), nm, P, N, C, UV, I)
