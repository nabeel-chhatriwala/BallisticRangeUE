# HUMANASSET round-trip test: mannequin reference skeleton -> Blender armature -> FBX (+ a tiny skinned mesh).
# usage: blender -b --python rt_test.py -- <out.fbx>
import sys, os, bpy, bmesh
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import brh_skel as K
out = sys.argv[sys.argv.index("--") + 1]
for o in list(bpy.data.objects): bpy.data.objects.remove(o)
fr = K.manny_frames_bl()
order = [b["name"] for b in K.load_manny()]
arm = K.build_armature("Armature", order, {n: fr[n][1] for n in order}, {n: fr[n][0] for n in order})
# tiny skinned mesh: a 4 cm cube at the head of each main deform bone, 100% weight
me = bpy.data.meshes.new("RTMesh"); ob = bpy.data.objects.new("RTMesh", me)
bpy.context.scene.collection.objects.link(ob)
bm = bmesh.new()
main = ["pelvis", "spine_03", "head", "upperarm_l", "lowerarm_l", "hand_l", "upperarm_r", "lowerarm_r", "hand_r", "thigh_l", "calf_l", "foot_l", "thigh_r", "calf_r", "foot_r"]
groups = []
for n in main:
    c = fr[n][1].translation
    r = bmesh.ops.create_cube(bm, size=0.04)
    for v in r["verts"]: v.co += c
    groups.append((n, [v.index for v in r["verts"]] if False else r["verts"]))
bm.verts.index_update()
idx = [(n, [v.index for v in vs]) for n, vs in groups]
bm.to_mesh(me); bm.free()
for n, vs in idx:
    g = ob.vertex_groups.new(name=n); g.add(vs, 1.0, "REPLACE")
ob.parent = arm
m = ob.modifiers.new("Armature", "ARMATURE"); m.object = arm
K.to_centimetres(arm, [ob])
K.export_fbx(out, [arm, ob])
print("RT OK", out)
