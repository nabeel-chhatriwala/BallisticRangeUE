# W9 MHCLOTH: dump the garment geometry of one variant (all Leader-Pose section FBX files) for the offline bakes.
#   br-blender -b --factory-startup --python bl_extract.py -- <variant dir with BRH_<v>_*.fbx> <out.npz>
# Output (npz): P (V,3) bind-pose positions in cm (UE axes: X fwd? -> we keep Blender axes, Z up), N (V,3) normals,
# tri (T,3) vertex ids, tuv1 (T,3,2) UV1 = "UVTex" (garment texture UVs), tuv0 (T,3,2) UV0 = "UVMap" (mask atlas),
# tslot (T,) slot index into slots (garment material slot names), section (T,) section index into sections.
import bpy, sys, os, glob
import numpy as np

argv = sys.argv[sys.argv.index("--") + 1:]
vdir, out = argv[0], argv[1]
WANT = argv[2] if len(argv) > 2 else "cloth"   # "cloth" (garment slots) or "skin" (the body skin slot)
files = sorted(f for f in glob.glob(os.path.join(vdir, "BRH_*.fbx"))
               if not any(k in os.path.basename(f) for k in ("_sev", "_cap_", "_anatomy")))
bpy.ops.wm.read_factory_settings(use_empty=True)
P, N, TRI, UV1, UV0, SL, SEC = [], [], [], [], [], [], []
slots, sections = [], []
voff = 0
for f in files:
    before = set(bpy.data.objects)
    bpy.ops.import_scene.fbx(filepath=f, use_custom_normals=True, ignore_leaf_bones=True)
    new = [o for o in bpy.data.objects if o not in before and o.type == "MESH"]
    sec = os.path.basename(f)[:-4]
    for o in new:
        me = o.data
        uvn = [u.name for u in me.uv_layers]
        if "UVMap" not in uvn or (WANT == "cloth" and "UVTex" not in uvn):
            print("MHCLOTH skip (uv layers %s) %s" % (uvn, o.name)); continue
        mw = o.matrix_world
        me.calc_loop_triangles()
        mats = [(m.name.split(".")[0] if m else "") for m in me.materials]
        cl = [i for i, m in enumerate(mats) if (m.lower().startswith("cloth") if WANT == "cloth" else m.lower() == "skin")]
        if not cl:
            continue
        co = np.array([tuple(mw @ v.co) for v in me.vertices], dtype=np.float64)
        nr = np.array([tuple((mw.to_3x3() @ v.normal).normalized()) for v in me.vertices], dtype=np.float64)
        u0 = me.uv_layers["UVMap"].data; u1 = me.uv_layers["UVTex"].data if "UVTex" in uvn else u0
        si = len(sections); sections.append(sec)
        for t in me.loop_triangles:
            if t.material_index not in cl:
                continue
            nm = mats[t.material_index]
            if nm not in slots:
                slots.append(nm)
            TRI.append([voff + t.vertices[0], voff + t.vertices[1], voff + t.vertices[2]])
            UV1.append([tuple(u1[l].uv) for l in t.loops]); UV0.append([tuple(u0[l].uv) for l in t.loops])
            SL.append(slots.index(nm)); SEC.append(si)
        P.append(co); N.append(nr); voff += len(co)
    for o in new:
        bpy.data.objects.remove(o, do_unlink=True)
    for o in [o for o in bpy.data.objects if o not in before]:
        bpy.data.objects.remove(o, do_unlink=True)
P = np.concatenate(P); N = np.concatenate(N)
# unit: the FBX importer gives metres for the UE-exported scale; convert to cm from the overall height
h = P[:, 2].max() - P[:, 2].min()
scale = 100.0 if h < 5 else 1.0
np.savez_compressed(out, P=P * scale, N=N, tri=np.array(TRI, np.int64), tuv1=np.array(UV1, np.float32), tuv0=np.array(UV0, np.float32),
                    tslot=np.array(SL, np.int32), section=np.array(SEC, np.int32), slots=np.array(slots), sections=np.array(sections))
print("MHCLOTH extract %s: %d verts %d cloth tris, slots %s, height %.1f cm (scale %g)" % (vdir, len(P), len(TRI), slots, h * scale, scale))
