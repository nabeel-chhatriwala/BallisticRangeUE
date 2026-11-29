# W9 MHGEN (Blender): BR torso skin+cloth near the neck (z > ring - 25 cm) as JSON (UE cm) for seam visualisation
import bpy, json, os, sys
a = sys.argv[sys.argv.index("--") + 1:]; V = a[0]; OUT = a[1]
R = "/mnt/c/Users/confido_employee"
src = f"{R}/ue_assets_human2" if V.endswith("h") else f"{R}/ue_assets_human"
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=f"{src}/{V}/BRH_{V}_torso.fbx")
o = [x for x in bpy.data.objects if x.type == "MESH"][0]; me = o.data; mw = o.matrix_world
seam = json.load(open(f"{R}/ue_scripts/mh/src/{V}/seam.json")); zr = seam["center"][2]
mats = [m.name if m else "" for m in me.materials]
vid = {}; V_ = []; T = []; M = []
for p in me.polygons:
    ws = [mw @ me.vertices[i].co for i in p.vertices]
    if max(w.z for w in ws) * 100 < zr - 25: continue
    ids = []
    for i, w in zip(p.vertices, ws):
        if i not in vid:
            vid[i] = len(V_); V_.append([w.x * 100, -w.y * 100, w.z * 100])
        ids.append(vid[i])
    for k in range(1, len(ids) - 1):
        T.append([ids[0], ids[k + 1], ids[k]]); M.append(mats[p.material_index])
json.dump({"verts": V_, "tris": T, "mat": M}, open(f"{OUT}/{V}/torso_top.json", "w"))
print("BRMH torso", V, len(V_), len(T), set(M))
