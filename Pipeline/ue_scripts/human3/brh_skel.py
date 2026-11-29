# HUMANASSET: UE5-mannequin skeleton helpers for Blender (used by build_variant.py / rt_test.py).
# UE space (cm, left-handed, Z up, mannequin faces +Y) <-> Blender space (m, right-handed, Z up, faces -Y):
#   p_bl = S p_ue / 100, R_bl = S R_ue S with S = diag(1,-1,1)  (what the UE FBX importer undoes: y -> -y).
# A Blender bone's rest matrix IS the FBX joint frame when exported with primary_bone_axis='Y', secondary 'X' (defaults),
# so bones are built with edit_bone.matrix = desired frame (bone tails then point along the joint's local Y; harmless).
import json, math
import bpy
from mathutils import Matrix, Quaternion, Vector

REF = "/mnt/c/Users/confido_employee/ue_assets_human/ref/mannequin_skeleton.json"
S = Matrix(((1, 0, 0), (0, -1, 0), (0, 0, 1)))


def load_manny():
    d = json.load(open(REF))
    return d["bones"]


def ue_q_to_bl_m3(q):
    x, y, z, w = q
    R = Quaternion((w, x, y, z)).to_matrix()
    return S @ R @ S


def ue_t_to_bl(t):
    return Vector((t[0], -t[1], t[2])) / 100.0


def manny_frames_bl():
    """{name: (parent, Matrix4 world frame in Blender space)} for the mannequin reference pose."""
    out = {}
    for b in load_manny():
        M = ue_q_to_bl_m3(b["world_q"]).to_4x4()
        M.translation = ue_t_to_bl(b["world_t"])
        out[b["name"]] = (b["parent"], M)
    return out


def build_armature(name, order, frames, parents, bone_len=0.03):
    """order: bone names (parents first); frames: {name: Matrix4 (Blender armature space)}; parents: {name: parent}."""
    arm = bpy.data.armatures.new(name)
    obj = bpy.data.objects.new(name, arm)
    bpy.context.scene.collection.objects.link(obj)
    bpy.context.view_layer.objects.active = obj
    for o in bpy.context.selected_objects:
        o.select_set(False)
    obj.select_set(True)
    bpy.ops.object.mode_set(mode="EDIT")
    ebs = {}
    for n in order:
        eb = arm.edit_bones.new(n)
        eb.head = (0, 0, 0)
        eb.tail = (0, bone_len, 0)
        eb.matrix = frames[n]
        ebs[n] = eb
    for n in order:
        p = parents.get(n)
        if p:
            ebs[n].parent = ebs[p]
            ebs[n].use_connect = False
    bpy.ops.object.mode_set(mode="OBJECT")
    return obj


def to_centimetres(arm, meshes):
    """Blender units -> centimetres before the FBX export (scene unit scale 0.01, armature bones and mesh data x100).
    With metre units the exporter puts the x100 unit scale on the Armature object and UE then bakes it into the ROOT
    bone (root scale 100, child translations in metres): mannequin animations, whose root scale is 1, then shrink the
    character 100x. With 1 BU = 1 cm nothing is scaled."""
    import bpy
    from mathutils import Matrix
    if bpy.context.scene.unit_settings.scale_length == 0.01:
        return
    bpy.context.view_layer.objects.active = arm
    for o in [x for x in bpy.context.scene.objects if x is not None]:
        o.select_set(False)
    arm.select_set(True)
    bpy.ops.object.mode_set(mode="EDIT")
    for eb in arm.data.edit_bones:
        h, t = eb.head * 100.0, eb.tail * 100.0
        r = eb.roll
        eb.head = h; eb.tail = t; eb.roll = r
    bpy.ops.object.mode_set(mode="OBJECT")
    for m in meshes:
        m.data.transform(Matrix.Scale(100.0, 4))
        m.data.update()
    bpy.context.scene.unit_settings.scale_length = 0.01


def export_fbx(path, objs):
    for o in [x for x in bpy.context.scene.objects if x is not None]:
        o.select_set(False)
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    bpy.ops.export_scene.fbx(filepath=path, use_selection=True, object_types={"ARMATURE", "MESH"},
                             apply_unit_scale=True, global_scale=1.0, apply_scale_options="FBX_SCALE_NONE",
                             axis_forward="-Z", axis_up="Y", primary_bone_axis="Y", secondary_bone_axis="X",
                             add_leaf_bones=False, use_armature_deform_only=False, bake_anim=False,
                             mesh_smooth_type="FACE", use_tspace=True, use_mesh_modifiers=True,
                             use_triangles=False, path_mode="STRIP", embed_textures=False)
