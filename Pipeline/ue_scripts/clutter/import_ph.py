# CLUTTER: import the fetched CC0 Poly Haven models (ue_assets_clutter/dl/<id>/<id>.gltf) -> /Game/Range/Clutter/PH/<id>,
# materials -> M_BR_PBR MIs (/Game/Range/Clutter/MI/MI_CLT_<mesh>), keep glTF normals, Nanite on (opaque).  run.sh gpu import_ph.py
# CARGS {"ids": [...]} limits the set; already-imported ids are skipped unless "force".
import json, os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/clutter")
import importlib, clutlib
importlib.reload(clutlib)
from clutlib import *
A = args()
GLB = "C:/Users/confido_employee/ue_assets_clutter/glb"
ids = A.get("ids") or (sorted(os.listdir(DL)) + ["glb:" + f[:-4] for f in sorted(os.listdir(GLB)) if f.endswith(".glb")])
inv = {}
for aid in ids:
    if aid.startswith("glb:"):       # Blender-made (blender/tarps.py) -> /Game/Range/Clutter/Made/<name>
        aid = aid[4:]; src = "%s/%s.glb" % (GLB, aid); dest = "%s/Made/%s" % (ROOT, aid)
    else:
        src = "%s/%s/%s.gltf" % (DL, aid, aid); dest = "%s/%s" % (PHR, aid)
    if not os.path.exists(src):
        L("CLTIMP missing %s" % src); continue
    if not eal.does_directory_exist(dest) or A.get("force"):
        imp(src, dest)
    for m in meshes_in(dest):
        conv = {}
        for i, sm in enumerate(m.static_materials):
            mi = sm.material_interface
            if isinstance(mi, unreal.MaterialInstance) and not mi.get_path_name().startswith(MIF):
                key = mi.get_path_name()
                if key not in conv:
                    conv[key] = mi_from_gltf(mi, "MI_CLT_%s" % mi.get_name().replace(".", "_"))
                m.set_material(i, conv[key])
        mesh_settings(m, nanite=True)
        mn, mx, sz = bbox(m)
        inv[m.get_path_name().split(".")[0]] = {"id": aid, "size_cm": [round(sz.x, 1), round(sz.y, 1), round(sz.z, 1)], "zmin": round(mn.z, 2),
                                                "tris": m.get_num_triangles(0), "mats": [s.material_interface.get_name() if s.material_interface else None for s in m.static_materials]}
        L("CLTIMP mesh %s size=(%.0f %.0f %.0f) tris=%d" % (m.get_name(), sz.x, sz.y, sz.z, m.get_num_triangles(0)))
old = json.load(open(HERE + "/inv.json")) if os.path.exists(HERE + "/inv.json") else {}
old.update(inv)
json.dump(old, open(HERE + "/inv.json", "w"), indent=1)
L("CLTIMP DONE %d meshes" % len(inv))
