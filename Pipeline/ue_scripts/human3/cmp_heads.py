# W8 FACE: compare a rebuilt head FBX (with morphs) against the shipped head FBX: vertex count, positions, UV0, weights.
#   br-blender -b --python cmp_heads.py -- <old.fbx> <new.fbx>
import sys, bpy
from mathutils import kdtree
a = sys.argv[sys.argv.index("--") + 1:]
def load(p):
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    bpy.ops.import_scene.fbx(filepath=p)
    ms = [o for o in bpy.data.objects if o.type == "MESH"]
    o = ms[0]
    me = o.data
    co = [v.co.copy() for v in me.vertices]
    uv = {}
    if me.uv_layers:
        l0 = me.uv_layers[0].data
        for p_ in me.polygons:
            for li in p_.loop_indices:
                uv[me.loops[li].vertex_index] = tuple(round(x, 5) for x in l0[li].uv)
    gn = {g.index: g.name for g in o.vertex_groups}
    w = [sorted((gn[g.group], round(g.weight, 3)) for g in v.groups if g.weight > 0.01) for v in me.vertices]
    nk = len(me.shape_keys.key_blocks) - 1 if me.shape_keys else 0
    return co, uv, w, nk, len(me.polygons), [m.name for m in me.materials]
A = load(a[0]); B = load(a[1])
print("CMP verts", len(A[0]), len(B[0]), "faces", A[4], B[4], "keys", A[3], B[3], "slots", A[5] == B[5], A[5], B[5])
kd = kdtree.KDTree(len(A[0]))
for i, c in enumerate(A[0]):
    kd.insert(c, i)
kd.balance()
mx = 0.0; uvbad = 0; wbad = 0
for j, c in enumerate(B[0]):
    _, i, d = kd.find(c)
    mx = max(mx, d)
    if A[1].get(i) != B[1].get(j):
        uvbad += 1
    if A[2][i] != B[2][j]:
        wbad += 1
same_idx = len(A[0]) == len(B[0]) and all((A[0][i] - B[0][i]).length < 1e-4 for i in range(len(A[0])))
uv_idx = sum(1 for i in range(len(A[0])) if A[1].get(i) != B[1].get(i)) if same_idx else -1
print("CMP index order same", same_idx, "uv mismatches by index", uv_idx)
print("CMP max position diff (file units) %.6f, uv mismatches %d, weight mismatches %d" % (mx, uvbad, wbad))
