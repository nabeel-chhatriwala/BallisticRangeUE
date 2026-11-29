# HUMANASSET: build one generated (fictional, adult) human variant in Blender with MPFB2 + MakeHuman CC0 assets and export
# a UE5-mannequin-compatible skeletal mesh FBX.
#   blender -b --python build_variant.py -- <variant_id> [--blend]
# Inputs : variants.json (this folder), MPFB2 user data (CC0 asset packs), ue_assets_human/ref/mannequin_skeleton.json
# Outputs: C:\Users\confido_employee\ue_assets_human2\<id>\BRH_<id>.fbx + manifest.json, shared textures in ue_assets_human2\tex\
#
# Pipeline (why): MakeHuman's base mesh has one non-overlapping UV atlas for the skin and artist-made weights for its
# 163-bone "default" rig (5 spine bones, split upper/lower arm and leg) -> we keep MH's weights and REBIN them onto the
# exact 161-bone UE5 mannequin hierarchy (same names, parents, joint-axis conventions). Every UE bone frame is the
# mannequin's reference frame rotated by D (the rotation that carries the mannequin's limb segment onto ours, incl. twist
# from a secondary landmark), placed at the MH joint positions. So mannequin animation (local rotations) moves the same
# anatomy the same way, while every body keeps its own proportions (bone translation retargeting = Skeleton).
import sys, os, json, math, random, shutil, re
import bpy, bmesh
from mathutils import Matrix, Vector

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import brh_skel as K
from bl_ext.blender_org.mpfb.services.humanservice import HumanService
from bl_ext.blender_org.mpfb.services.targetservice import TargetService
from bl_ext.blender_org.mpfb.services.locationservice import LocationService

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
VID = argv[0]
SAVE_BLEND = "--blend" in argv
OUTROOT = "/mnt/c/Users/confido_employee/ue_assets_human3"   # W8 FACE: face exports only
SRCROOT = "/mnt/c/Users/confido_employee/ue_assets_human2"   # the set this head belongs to (textures stay there)
OUT = os.path.join(OUTROOT, VID)
TEXOUT = os.path.join(SRCROOT, "tex")
os.makedirs(OUT, exist_ok=True); os.makedirs(TEXOUT, exist_ok=True)
VARS = json.load(open(os.path.join(HERE, "variants.json")))["variants"]
FACE_ONLY = "--full" not in argv   # W8 FACE: default = only the head + severed head (with morph targets) are exported
V = VARS[VID]
SYS = LocationService.get_mpfb_data()
USR = LocationService.get_user_data()
LOG = []


def log(*a):
    s = " ".join(str(x) for x in a)
    LOG.append(s)
    print("BRH", s)


def ufile(rel):
    return os.path.join(USR, rel)


# ------------------------------------------------------------------------------------------------ 1. MakeHuman body
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
mac = TargetService.get_default_macro_info_dict()
for k, v in V["macros"].items():
    if k == "race":
        mac["race"] = dict(v)
    else:
        mac[k] = v
bm = HumanService.create_human(mask_helpers=True, detailed_helpers=True, extra_vertex_groups=True, feet_on_ground=True,
                               scale=0.1, macro_detail_dict=mac)
bm.name = "BRH_" + VID

# unique fictional face: small random offsets of MakeHuman's face / head detail targets (seeded per variant)
TJ = json.load(open(os.path.join(SYS, "targets", "target.json")))
rng = random.Random(V["face_seed"])
cats = [(g, c) for g in ["head", "nose", "mouth", "eyes", "chin", "cheek", "forehead", "eyebrows", "ears", "neck"]
        for c in TJ[g]["categories"]]
picked = rng.sample(cats, 22)
applied = []
for g, c in picked:
    w = rng.uniform(0.08, 0.38)
    sign = 1 if rng.random() < 0.5 else -1
    op = c.get("opposites")
    if op is None:  # single-sided shape target (head-oval ...)
        names = list(c["targets"])
    elif c["has_left_and_right"]:
        names = [op["positive-left"], op["positive-right"]] if sign > 0 else [op["negative-left"], op["negative-right"]]
    else:
        names = [op["positive-unsided"] if sign > 0 else op["negative-unsided"]]
    for n in names:
        p = os.path.join(SYS, "targets", g, n + ".target.gz")
        if n and os.path.exists(p):
            TargetService.load_target(bm, p, weight=w * (1.0 + rng.uniform(-0.08, 0.08)))
            applied.append("%s=%.2f" % (n, w))
for rel, w in V.get("extra_targets", {}).items():  # body-shape detail (e.g. belly / waist for the heavy builds)
    p = os.path.join(SYS, "targets", rel + ".target.gz")
    if os.path.exists(p):
        TargetService.load_target(bm, p, weight=w)
        applied.append("%s=%.2f" % (rel, w))
    else:
        log("WARN missing target", rel)
log("face targets:", len(applied))
TargetService.bake_targets(bm)

rig = HumanService.add_builtin_rig(bm, "default", import_weights=True)
assert rig.matrix_world == Matrix.Identity(4)

# ------------------------------------------------------------------------------------------------ 2. assets
def mhclo_material(mhclo_path):
    for line in open(mhclo_path, encoding="utf-8", errors="ignore"):
        if line.startswith("material "):
            return os.path.normpath(os.path.join(os.path.dirname(mhclo_path), line.split(None, 1)[1].strip()))
    return None


def parse_mhmat(path):
    d = {}
    if not path or not os.path.exists(path):
        return d
    for line in open(path, encoding="utf-8", errors="ignore"):
        line = line.strip()
        if not line or line.startswith("#") or line.startswith("//"):
            continue
        k, _, v = line.partition(" ")
        d[k] = v.strip()
    d["_dir"] = os.path.dirname(path)
    return d


PARTS = []  # (role, object, mhmat dict, asset rel path)
eye_mhmat = ufile("eyes/materials/%s.mhmat" % V.get("eyes", "brown"))
for role, kind, rel in [("eyes", "Eyes", "eyes/high-poly/high-poly.mhclo"), ("eyebrows", "Eyebrows", V["eyebrows"]),
                        ("eyelashes", "Eyelashes", V["eyelashes"]), ("teeth", "Teeth", "teeth/teeth_base/teeth_base.mhclo"),
                        ("tongue", "Tongue", "tongue/tongue01/tongue01.mhclo"), ("hair", "Hair", V["hair"])] + \
                       [("cloth", "Clothes", c) for c in V["clothes"]]:
    if not rel:
        continue
    o = HumanService.add_mhclo_asset(ufile(rel), bm, asset_type=kind, subdiv_levels=0, material_type="MAKESKIN")
    mm = parse_mhmat(eye_mhmat if role == "eyes" else mhclo_material(ufile(rel)))
    PARTS.append((role, o, mm, rel))
    log("asset", role, rel, "verts", len(o.data.vertices), "tris", sum(len(p.vertices) - 2 for p in o.data.polygons))

# ------------------------------------------------------------------------------------------------ 2b. W8 FACE morph targets
import brh_face as FX
FACEINFO = {"targets": FX.load_targets(bm, log)}
FACEINFO["attrs"] = FX.keys_to_attrs([bm] + [o for _, o, _, _ in PARTS], log)

# ------------------------------------------------------------------------------------------------ 3. clean the body
for m in list(bm.modifiers):
    if m.type != "ARMATURE":
        bm.modifiers.remove(m)
for role, o, mm, rel in PARTS:
    for m in list(o.modifiers):
        if m.type not in ("ARMATURE",):
            o.modifiers.remove(m)


def group_members(obj, gname, thr=0.5):
    g = obj.vertex_groups.get(gname)
    if g is None:
        return set()
    out = set()
    gi = g.index
    for v in obj.data.vertices:
        for ge in v.groups:
            if ge.group == gi and ge.weight >= thr:
                out.add(v.index)
    return out


body_keep = group_members(bm, "body")
hidden = set()
for g in bm.vertex_groups:
    if g.name.startswith("Delete."):
        hidden |= group_members(bm, g.name, 0.5)
# map old->new vertex index after deleting helpers (to carry the 'hidden by clothes' set)
b = bmesh.new(); b.from_mesh(bm.data)
b.verts.ensure_lookup_table()
kill = [v for v in b.verts if v.index not in body_keep]
bmesh.ops.delete(b, geom=kill, context="VERTS")
b.verts.index_update()
b.to_mesh(bm.data); b.free()
# re-read 'hidden' via the Delete.* groups (indices changed)
hidden = set()
for g in bm.vertex_groups:
    if g.name.startswith("Delete."):
        hidden |= group_members(bm, g.name, 0.5)
for g in list(bm.vertex_groups):
    if g.name.startswith(("Delete.", "helper-", "joint-")) or g.name in ("HelperGeometry", "JointCubes", "body", "Left", "Mid", "Right"):
        bm.vertex_groups.remove(g)
me = bm.data
height = max(v.co.z for v in me.vertices)
b = bmesh.new(); b.from_mesh(me)
vol = b.calc_volume(signed=False)
b.free()
DENSITY = 1010.0  # kg/m3 whole-body incl. lung air (cf. Clauser et al. 1969: segment densities 1.03-1.11 g/cm3, trunk lower)
mass = vol * DENSITY
bmi = mass / (height * height)
log("body verts", len(me.vertices), "tris", sum(len(p.vertices) - 2 for p in me.polygons), "height_m %.3f vol_m3 %.4f mass_kg %.1f BMI %.1f" % (height, vol, mass, bmi))

# push the skin under clothes 3 mm inward (interior verts only: all 2-ring neighbours hidden), so animated skin does not
# poke through fabric; the skin stays (a hole in the clothes shows the wounded skin under it).
adj = {i: set() for i in range(len(me.vertices))}
for e in me.edges:
    a, c = e.vertices
    adj[a].add(c); adj[c].add(a)
ring1 = {i for i in hidden if adj[i] <= hidden}
interior = {i for i in ring1 if all(adj[j] <= hidden for j in adj[i])}
me.update()
push = {}
for i in ring1:
    push[i] = 0.003
for i in interior:
    push[i] = 0.007   # 7 mm deep under the fabric, 3 mm on the ring next to cuffs / collars (no visible step)
nrm = {i: me.vertices[i].normal.copy() for i in push}
for i, d in push.items():
    me.vertices[i].co -= nrm[i] * d
log("skin under clothes pushed in:", len(interior), "deep +", len(ring1) - len(interior), "edge of hidden", len(hidden))

# garment layering: skin < shoes < trousers < top (variants.json "layers" overrides; default = reverse of the clothes list,
# whose order is top, trousers, shoes)
import brh_post as BP0
cloth_parts = [o for role, o, mm, rel in PARTS if role == "cloth"]
order = list(reversed(cloth_parts))
lay = BP0.resolve_layers([bm] + order)
log("layering (verts moved under the outer layer):", lay)

# LOOK wave 5: hair cards over the hair proxy (proxy -> inset opaque scalp shell), subdivided body + garments
import brh_hair as BH
SUBDIV = V.get("subdiv", 1)
def subdivide(o, levels):
    if levels <= 0:
        return
    bpy.context.view_layer.objects.active = o
    for x in bpy.context.scene.objects:
        x.select_set(False)
    o.select_set(True)
    md_ = o.modifiers.new("SubD", "SUBSURF")
    md_.levels = levels; md_.render_levels = levels; md_.quality = 3
    md_.uv_smooth = "PRESERVE_BOUNDARIES"; md_.boundary_smooth = "PRESERVE_CORNERS"
    # armature modifier must not be evaluated before the subsurf is baked: apply only the subsurf
    bpy.ops.object.modifier_apply(modifier=md_.name)

def wrinkle(o, rel, strength=1.0):
    """LOOK wave 5: geometric fabric drape + creases around the bend joints (outward only, so the skin never pokes through).
    Creases = ridged sine bands perpendicular to the limb axis, warped by noise, weighted by a gaussian around the joint."""
    import mathutils.noise as MN
    if any(k in rel for k in ("shoe", "boot")):
        return
    joints = []
    for nm in ("lowerarm01.L", "lowerarm01.R", "lowerleg01.L", "lowerleg01.R", "upperarm01.L", "upperarm01.R", "upperleg01.L", "upperleg01.R", "spine03", "spine04"):
        bn = rig.data.bones.get(nm)
        if bn is not None:
            d = (bn.tail_local - bn.head_local)
            if d.length > 1e-6:
                joints.append((bn.head_local.copy(), d.normalized()))
    me_ = o.data
    me_.update()
    norms = [v.normal.copy() for v in me_.vertices]
    n_mod = 0
    for v, nrm_ in zip(me_.vertices, norms):
        p = v.co
        drape = MN.noise(p * 9.0) * 0.0012
        amp = 0.0
        for hd, dr in joints:
            dist = (p - hd).length
            if dist > 0.2:
                continue
            w = math.exp(-(dist / 0.07) ** 2)
            ax = (p - hd).dot(dr)
            warp = MN.noise(p * 14.0) * 0.5
            ridge = abs(math.sin((ax / 0.034 + warp) * math.pi))
            amp = max(amp, w * (0.0035 * (1.0 - ridge ** 0.7) + 0.0008))
        d_ = max(0.0, drape * 0.5 + 0.0006) + amp * strength
        v.co = v.co + nrm_ * d_
        n_mod += 1
    me_.update()
subdivide(bm, SUBDIV)
for role_, o_, mm_, rel_ in PARTS:
    if role_ == "cloth":
        subdivide(o_, V.get("cloth_subdiv", 1))
        wrinkle(o_, rel_, V.get("wrinkle", 1.0))
    elif role_ == "hair" and V.get("hair_style"):
        tmp_ = BH.cardify(o_, V["hair_style"], V["face_seed"], log)
        for x in bpy.context.scene.objects:
            x.select_set(False)
        n0_ = len(o_.data.vertices)
        o_.select_set(True); tmp_.select_set(True)
        bpy.context.view_layer.objects.active = o_
        bpy.ops.object.join()
        vg_ = o_.vertex_groups.get("head") or o_.vertex_groups.new(name="head")
        vg_.add(list(range(n0_, len(o_.data.vertices))), 1.0, "REPLACE")
        log("hair object:", len(o_.data.vertices), "verts", sum(len(p.vertices) - 2 for p in o_.data.polygons), "tris")

# ------------------------------------------------------------------------------------------------ 4. UE skeleton fit
MF = K.manny_frames_bl()
MANNY = K.load_manny()
ORDER = [x["name"] for x in MANNY]
MPAR = {x["name"]: x["parent"] for x in MANNY}
mp = {n: MF[n][1].translation.copy() for n in ORDER}
MR = {n: MF[n][1].to_3x3() for n in ORDER}
H = {bn.name: bn.head_local.copy() for bn in rig.data.bones}
T = {bn.name: bn.tail_local.copy() for bn in rig.data.bones}


def poly_point(pts, f):
    L = [0.0]
    for i in range(1, len(pts)):
        L.append(L[-1] + (pts[i] - pts[i - 1]).length)
    t = f * L[-1]
    for i in range(1, len(pts)):
        if t <= L[i] or i == len(pts) - 1:
            seg = (L[i] - L[i - 1]) or 1e-9
            return pts[i - 1].lerp(pts[i], (t - L[i - 1]) / seg)


def poly_frac(pts, k):
    L = [0.0]
    for i in range(1, len(pts)):
        L.append(L[-1] + (pts[i] - pts[i - 1]).length)
    return L[k] / L[-1]


P = {"root": Vector((0, 0, 0))}
P["pelvis"] = H["spine05"].copy()
P["neck_01"] = H["neck01"].copy()
P["head"] = H["head"].copy()
sp_m = [mp[n] for n in ["pelvis", "spine_01", "spine_02", "spine_03", "spine_04", "spine_05", "neck_01"]]
sp_h = [H["spine05"], H["spine04"], H["spine03"], H["spine02"], H["spine01"], H["neck01"]]
for k, n in enumerate(["spine_01", "spine_02", "spine_03", "spine_04", "spine_05"], start=1):
    P[n] = poly_point(sp_h, poly_frac(sp_m, k))
nk_m = [mp["neck_01"], mp["neck_02"], mp["head"]]
P["neck_02"] = poly_point([H["neck01"], H["neck02"], H["neck03"], H["head"]], poly_frac(nk_m, 1))
FING = [("index", 2), ("middle", 3), ("ring", 4), ("pinky", 5)]
for s, S_ in (("l", "L"), ("r", "R")):
    P["clavicle_" + s] = H["clavicle." + S_]
    P["upperarm_" + s] = H["upperarm01." + S_]
    P["lowerarm_" + s] = H["lowerarm01." + S_]
    P["hand_" + s] = H["wrist." + S_]
    for f, k in FING:
        P["%s_metacarpal_%s" % (f, s)] = H["metacarpal%d.%s" % (k - 1, S_)]
        for j in (1, 2, 3):
            P["%s_0%d_%s" % (f, j, s)] = H["finger%d-%d.%s" % (k, j, S_)]
    for j in (1, 2, 3):
        P["thumb_0%d_%s" % (j, s)] = H["finger1-%d.%s" % (j, S_)]
    P["thigh_" + s] = H["upperleg01." + S_]
    P["calf_" + s] = H["lowerleg01." + S_]
    P["foot_" + s] = H["foot." + S_]
    P["ball_" + s] = (H["toe2-1." + S_] + H["toe3-1." + S_] + H["toe4-1." + S_]) / 3.0


def frame(p, s):
    x = p.normalized()
    y = (s - x * s.dot(x))
    if y.length < 1e-6:
        y = Vector((0, 0, 1)) - x * x.z
    y.normalize()
    z = x.cross(y)
    return Matrix((x, y, z)).transposed()


LAT = lambda Q: Q["thigh_l"] - Q["thigh_r"]
FWD = lambda Q: Vector((0, -1, 0))
SPEC = {"pelvis": (lambda Q: Q["neck_01"] - Q["pelvis"], LAT)}
chain = ["spine_01", "spine_02", "spine_03", "spine_04", "spine_05", "neck_01", "neck_02", "head"]
for a, c in zip(chain[:-1], chain[1:]):
    SPEC[a] = ((lambda a, c: (lambda Q: Q[c] - Q[a]))(a, c), LAT)
for s in ("l", "r"):
    knu = (lambda s: (lambda Q: Q["index_01_" + s] - Q["pinky_01_" + s]))(s)
    SPEC["clavicle_" + s] = ((lambda s: lambda Q: Q["upperarm_" + s] - Q["clavicle_" + s])(s), FWD)
    SPEC["upperarm_" + s] = ((lambda s: lambda Q: Q["lowerarm_" + s] - Q["upperarm_" + s])(s), (lambda s: lambda Q: Q["hand_" + s] - Q["lowerarm_" + s])(s))
    SPEC["lowerarm_" + s] = ((lambda s: lambda Q: Q["hand_" + s] - Q["lowerarm_" + s])(s), knu)
    SPEC["hand_" + s] = ((lambda s: lambda Q: Q["middle_01_" + s] - Q["hand_" + s])(s), knu)
    for f, k in FING:
        SPEC["%s_metacarpal_%s" % (f, s)] = ((lambda f, s: lambda Q: Q["%s_01_%s" % (f, s)] - Q["%s_metacarpal_%s" % (f, s)])(f, s), knu)
        for j in (1, 2):
            SPEC["%s_0%d_%s" % (f, j, s)] = ((lambda f, j, s: lambda Q: Q["%s_0%d_%s" % (f, j + 1, s)] - Q["%s_0%d_%s" % (f, j, s)])(f, j, s), knu)
    for j in (1, 2):
        SPEC["thumb_0%d_%s" % (j, s)] = ((lambda j, s: lambda Q: Q["thumb_0%d_%s" % (j + 1, s)] - Q["thumb_0%d_%s" % (j, s)])(j, s), knu)
    foot_fwd = (lambda s: lambda Q: Q["ball_" + s] - Q["foot_" + s])(s)
    SPEC["thigh_" + s] = ((lambda s: lambda Q: Q["calf_" + s] - Q["thigh_" + s])(s), foot_fwd)
    SPEC["calf_" + s] = ((lambda s: lambda Q: Q["foot_" + s] - Q["calf_" + s])(s), foot_fwd)
    SPEC["foot_" + s] = (foot_fwd, LAT)
# same D as another bone (no child landmark)
SAME = {"head": None}
for s in ("l", "r"):
    SAME["ball_" + s] = "foot_" + s
    SAME["thumb_03_" + s] = "thumb_02_" + s
    for f, k in FING:
        SAME["%s_03_%s" % (f, s)] = "%s_02_%s" % (f, s)
D = {"root": Matrix.Identity(3)}
for n, (pf, sf) in SPEC.items():
    D[n] = frame(pf(P), sf(P)) @ frame(pf(mp), sf(mp)).transposed()
for n, ref in SAME.items():
    D[n] = Matrix.Identity(3) if ref is None else D[ref]
# twist bones: on the parent segment at the mannequin's fraction; frames follow the parent
TWIST = {}
for s in ("l", "r"):
    for tw, par, child in [("upperarm_twist_01", "upperarm", "lowerarm"), ("upperarm_twist_02", "upperarm", "lowerarm"),
                           ("lowerarm_twist_01", "lowerarm", "hand"), ("lowerarm_twist_02", "lowerarm", "hand"),
                           ("thigh_twist_01", "thigh", "calf"), ("thigh_twist_02", "thigh", "calf"),
                           ("calf_twist_01", "calf", "foot"), ("calf_twist_02", "calf", "foot")]:
        a, c, t = par + "_" + s, child + "_" + s, tw + "_" + s
        seg = mp[c] - mp[a]
        f = (mp[t] - mp[a]).dot(seg) / seg.length_squared
        P[t] = P[a].lerp(P[c], f)
        D[t] = D[a]
        TWIST[t] = (a, c, f)
mh_height = height
manny_height = 1.80  # SK_Mannequin (Manny) stature ~180 cm
gscale = mh_height / manny_height


def seg_scale(n):
    # scale of a helper bone's offset from its parent: the parent's own segment ratio when it has one
    for a, cs in [("upperarm", "lowerarm"), ("lowerarm", "hand"), ("thigh", "calf"), ("calf", "foot"), ("clavicle", "upperarm"), ("hand", "middle_01")]:
        for s in ("l", "r"):
            if n == a + "_" + s:
                return (P[cs + "_" + s] - P[n]).length / max(1e-6, (mp[cs + "_" + s] - mp[n]).length)
    return gscale


FR = {}
IKCOPY = {"ik_foot_l": "foot_l", "ik_foot_r": "foot_r", "ik_hand_gun": "hand_r", "ik_hand_r": "hand_r", "ik_hand_l": "hand_l"}
for n in ORDER:
    par = MPAR[n]
    if n in IKCOPY:
        continue
    if n not in P:
        # helper / corrective bone: offset from the parent like the mannequin's, rotated by D(parent), scaled
        anchor = par
        while anchor not in D:
            anchor = MPAR[anchor]
        D[n] = D[anchor]
        P[n] = P[par] + D[anchor] @ (mp[n] - mp[par]) * seg_scale(anchor if anchor == par else par)
    M = (D[n] @ MR[n]).to_4x4()
    M.translation = P[n]
    FR[n] = M
for n, src in IKCOPY.items():
    FR[n] = FR[src].copy()
for n in ("ik_hand_root", "ik_foot_root", "interaction", "center_of_mass", "root"):
    FR[n] = Matrix.Identity(4)
miss = [n for n in ORDER if n not in FR]
assert not miss, miss
ang = {n: math.degrees(Matrix.to_quaternion(D[n]).angle) for n in SPEC}
log("D angles (deg) max:", "%.1f" % max(ang.values()), sorted(ang.items(), key=lambda x: -x[1])[:6])

arm = K.build_armature("Armature", ORDER, FR, MPAR)

# ------------------------------------------------------------------------------------------------ 5. weights -> UE bones
DIRECT = {"root": "pelvis", "pelvis.L": "pelvis", "pelvis.R": "pelvis", "head": "head"}
for s, S_ in (("l", "L"), ("r", "R")):
    DIRECT["clavicle." + S_] = "clavicle_" + s
    DIRECT["shoulder01." + S_] = "clavicle_" + s
    DIRECT["wrist." + S_] = "hand_" + s
    DIRECT["foot." + S_] = "foot_" + s
    for f, k in FING:
        DIRECT["metacarpal%d.%s" % (k - 1, S_)] = "%s_metacarpal_%s" % (f, s)
        for j in (1, 2, 3):
            DIRECT["finger%d-%d.%s" % (k, j, S_)] = "%s_0%d_%s" % (f, j, s)
    for j in (1, 2, 3):
        DIRECT["finger1-%d.%s" % (j, S_)] = "thumb_0%d_%s" % (j, s)
    for t in range(1, 6):
        for j in (1, 2, 3):
            DIRECT["toe%d-%d.%s" % (t, j, S_)] = "ball_" + s
AXIAL = {"spine05", "spine04", "spine03", "spine02", "spine01", "breast.L", "breast.R", "neck01", "neck02", "neck03"}
AXB = ["spine_01", "spine_02", "spine_03", "spine_04", "spine_05", "neck_01", "neck_02"]
AXJ = [P[n] for n in AXB] + [P["head"]]
LIMB = {}
for s, S_ in (("l", "L"), ("r", "R")):
    LIMB["upperarm01." + S_] = LIMB["upperarm02." + S_] = ("upperarm_" + s, "lowerarm_" + s, [("upperarm_" + s, 0.08), ("upperarm_twist_01_" + s, 0.42), ("upperarm_twist_02_" + s, 0.78)])
    LIMB["lowerarm01." + S_] = LIMB["lowerarm02." + S_] = ("lowerarm_" + s, "hand_" + s, [("lowerarm_" + s, 0.1), ("lowerarm_twist_02_" + s, 0.42), ("lowerarm_twist_01_" + s, 0.8)])
    LIMB["upperleg01." + S_] = LIMB["upperleg02." + S_] = ("thigh_" + s, "calf_" + s, [("thigh_" + s, 0.1), ("thigh_twist_01_" + s, 0.42), ("thigh_twist_02_" + s, 0.78)])
    LIMB["lowerleg01." + S_] = LIMB["lowerleg02." + S_] = ("calf_" + s, "foot_" + s, [("calf_" + s, 0.12), ("calf_twist_02_" + s, 0.45), ("calf_twist_01_" + s, 0.8)])
NONBONE = {"ears", "fingernails", "genitals", "lips", "nipple", "nippleTip", "scalp", "toenails"}


def tent(f, centers):
    # piecewise-linear partition of unity over ordered centers
    if f <= centers[0][1]:
        return [(centers[0][0], 1.0)]
    if f >= centers[-1][1]:
        return [(centers[-1][0], 1.0)]
    for (n0, c0), (n1, c1) in zip(centers[:-1], centers[1:]):
        if c0 <= f <= c1:
            u = (f - c0) / (c1 - c0)
            return [(n0, 1 - u), (n1, u)]


AXC = []
_acc = 0.0
_L = [0.0]
for i in range(1, len(AXJ)):
    _L.append(_L[-1] + (AXJ[i] - AXJ[i - 1]).length)
for i, n in enumerate(AXB):
    AXC.append((n, (_L[i] + _L[i + 1]) * 0.5 / _L[-1]))


def axial_frac(co):
    # arc-length parameter of the closest point on the axial polyline
    best = (1e9, 0.0)
    for i in range(len(AXJ) - 1):
        a, c = AXJ[i], AXJ[i + 1]
        d = c - a
        t = max(0.0, min(1.0, (co - a).dot(d) / d.length_squared))
        dist = (a + d * t - co).length
        if dist < best[0]:
            best = (dist, (_L[i] + t * d.length) / _L[-1])
    return best[1]


unmapped = {}


def remap(obj):
    gi = {g.index: g.name for g in obj.vertex_groups}
    neww = []
    for v in obj.data.vertices:
        acc = {}
        co = v.co
        for ge in v.groups:
            nm = gi[ge.group]; w = ge.weight
            if w <= 0 or nm in NONBONE or nm.startswith(("Delete.", "helper-", "joint-")) or nm in ("HelperGeometry", "JointCubes", "body", "Left", "Mid", "Right"):
                continue
            if nm in DIRECT:
                acc[DIRECT[nm]] = acc.get(DIRECT[nm], 0) + w
            elif nm in AXIAL:
                for bn, ww in tent(axial_frac(co), AXC):
                    acc[bn] = acc.get(bn, 0) + w * ww
            elif nm in LIMB:
                a, c, centers = LIMB[nm]
                d = P[c] - P[a]
                f = max(0.0, min(1.0, (co - P[a]).dot(d) / d.length_squared))
                for bn, ww in tent(f, centers):
                    acc[bn] = acc.get(bn, 0) + w * ww
            elif nm in rig.data.bones:
                acc["head"] = acc.get("head", 0) + w  # face / jaw / eye / tongue bones
            else:
                unmapped[nm] = unmapped.get(nm, 0) + 1
        items = sorted(acc.items(), key=lambda x: -x[1])[:6]
        s = sum(w for _, w in items)
        if s <= 1e-6:
            items, s = [("head" if co.z > P["neck_02"].z else "pelvis", 1.0)], 1.0
        neww.append([(n, w / s) for n, w in items if w / s > 0.004])
    for g in list(obj.vertex_groups):
        obj.vertex_groups.remove(g)
    groups = {}
    for i, lst in enumerate(neww):
        for n, w in lst:
            g = groups.get(n)
            if g is None:
                g = groups[n] = obj.vertex_groups.new(name=n)
            g.add([i], w, "REPLACE")
    obj.parent = arm
    obj.matrix_parent_inverse = Matrix.Identity(4)
    for m in list(obj.modifiers):
        obj.modifiers.remove(m)
    md = obj.modifiers.new("Armature", "ARMATURE")
    md.object = arm


remap(bm)
for role, o, mm, rel in PARTS:
    remap(o)
if unmapped:
    log("UNMAPPED groups:", unmapped)
bpy.data.objects.remove(rig)

# ------------------------------------------------------------------------------------------------ 6. materials + UVs
TEXMAP = {}  # material slot -> {"D": file, "N": file, ...}


def tex_copy(mm, key, asset_tag, suffix):
    if key not in mm:
        return None
    src = os.path.join(mm["_dir"], mm[key])
    if not os.path.exists(src):
        log("missing texture", src)
        return None
    base = re.sub(r"[^A-Za-z0-9_]", "_", asset_tag)
    dst_name = "T_%s_%s%s" % (base, suffix, os.path.splitext(src)[1].lower())
    dst = os.path.join(TEXOUT, dst_name)
    if not os.path.exists(dst) or os.path.getsize(dst) != os.path.getsize(src):
        shutil.copyfile(src, dst)
    return dst_name


def set_material(obj, slot):
    mat = bpy.data.materials.get(slot) or bpy.data.materials.new(slot)
    obj.data.materials.clear()
    obj.data.materials.append(mat)
    for p in obj.data.polygons:
        p.material_index = 0


def ensure_uvs(obj, repack=False):
    uvs = obj.data.uv_layers
    if len(uvs) == 0:
        uvs.new(name="UVMap")
    uvs[0].name = "UVMap"
    while len(uvs) > 1:
        uvs.remove(uvs[1])
    t = uvs.new(name="UVTex")
    for i, l in enumerate(uvs[0].data):
        t.data[i].uv = l.uv
    uvs.active_index = 0


skin_mm = parse_mhmat(ufile(V["skin"]))
skin_tag = os.path.basename(os.path.dirname(ufile(V["skin"])))
set_material(bm, "skin")
ensure_uvs(bm)
TEXMAP["skin"] = {"asset": V["skin"], "D": tex_copy(skin_mm, "diffuseTexture", "skin_" + skin_tag, "D"),
                  "N": tex_copy(skin_mm, "normalmapTexture", "skin_" + skin_tag, "N"),
                  "S": tex_copy(skin_mm, "specularTexture", "skin_" + skin_tag, "S")}
cloth_objs = []
for role, o, mm, rel in PARTS:
    tag = os.path.basename(os.path.dirname(rel)) if role != "eyes" else "eyes_" + V.get("eyes", "brown")  # one texture per iris colour
    slot = role if role != "cloth" else "cloth_" + re.sub(r"[^A-Za-z0-9]", "", tag)[:24]
    set_material(o, slot)
    ensure_uvs(o)
    TEXMAP[slot] = {"asset": rel, "D": tex_copy(mm, "diffuseTexture", tag, "D"), "N": tex_copy(mm, "normalmapTexture", tag, "N"),
                    "AO": tex_copy(mm, "aomapTexture", tag, "AO"), "S": tex_copy(mm, "specularTexture", tag, "S"),
                    "A": tex_copy(mm, "transparencymapTexture", tag, "A"), "role": role,
                    "tint": V.get("cloth_tint", {}).get(tag) if role == "cloth" else (V.get("hair_tint") if role == "hair" else None)}
    if role == "hair" and V.get("hair_style"):
        TEXMAP[slot]["D_orig"] = TEXMAP[slot]["D"]; TEXMAP[slot]["D"] = "T_BRH2_Hair_%s_D.png" % VID; TEXMAP[slot]["N"] = None
    if role == "cloth":
        cloth_objs.append(o)
# clothing: UV0 ("UVMap") = all garments packed into ONE non-overlapping atlas (mask space); UV1 ("UVTex") = original
if cloth_objs:
    for o in [x for x in bpy.context.scene.objects if x is not None]:
        o.select_set(False)
    for o in cloth_objs:
        o.select_set(True)
        o.data.uv_layers.active_index = 0
    bpy.context.view_layer.objects.active = cloth_objs[0]
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.context.scene.tool_settings.use_uv_select_sync = True
    bpy.ops.uv.select_all(action="SELECT")
    try:
        bpy.ops.uv.pack_islands(udim_source="CLOSEST_UDIM", rotate=True, margin_method="FRACTION", margin=0.004, merge_overlap=False, shape_method="CONCAVE")
    except TypeError:
        bpy.ops.uv.pack_islands(rotate=True, margin=0.004)
    bpy.ops.object.mode_set(mode="OBJECT")

# ------------------------------------------------------------------------------------------------ 7. UV overlap check
def uv_overlap(objs, res=1024):
    import array
    grid = bytearray(res * res)
    over = 0; total = 0
    for o in objs:
        uv = o.data.uv_layers["UVMap"].data
        me_ = o.data
        me_.calc_loop_triangles()
        for tri in me_.loop_triangles:
            pts = [uv[l].uv for l in tri.loops]
            xs = [p.x * res for p in pts]; ys = [p.y * res for p in pts]
            x0, x1 = max(0, int(min(xs))), min(res - 1, int(max(xs)))
            y0, y1 = max(0, int(min(ys))), min(res - 1, int(max(ys)))
            (ax, ay), (bx, by), (cx, cy) = zip(xs, ys)
            den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
            if abs(den) < 1e-12:
                continue
            for yy in range(y0, y1 + 1):
                py = yy + 0.5
                for xx in range(x0, x1 + 1):
                    px = xx + 0.5
                    l1 = ((by - cy) * (px - cx) + (cx - bx) * (py - cy)) / den
                    l2 = ((cy - ay) * (px - cx) + (ax - cx) * (py - cy)) / den
                    l3 = 1 - l1 - l2
                    if l1 > 0.02 and l2 > 0.02 and l3 > 0.02:  # strict interior (ignores shared edges)
                        k = yy * res + xx
                        if grid[k]:
                            over += 1
                        else:
                            grid[k] = 1; total += 1
    return over, total


ov_b = uv_overlap([bm])
ov_c = uv_overlap(cloth_objs) if cloth_objs else (0, 0)
if cloth_objs and ov_c[0] > 0.002 * max(1, ov_c[1]):
    # LOOK wave 5: a garment whose own UV mirrors left / right (cargo pants) overlaps itself -> blood masks would smear across the legs.
    # UV0 is the mask atlas only (textures read UV1), so re-unwrap UV0 of every garment (smart project) and repack the atlas.
    log("clothes UV0 overlap %.2f %% -> smart-project re-unwrap" % (100.0 * ov_c[0] / max(1, ov_c[1])))
    for o in [x for x in bpy.context.scene.objects if x is not None]:
        o.select_set(False)
    for o in cloth_objs:
        o.select_set(True)
        o.data.uv_layers.active_index = 0
    bpy.context.view_layer.objects.active = cloth_objs[0]
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.smart_project(angle_limit=math.radians(66), island_margin=0.004, scale_to_bounds=False)
    bpy.context.scene.tool_settings.use_uv_select_sync = True
    bpy.ops.uv.select_all(action="SELECT")
    try:
        bpy.ops.uv.pack_islands(udim_source="CLOSEST_UDIM", rotate=True, margin_method="FRACTION", margin=0.004, merge_overlap=False, shape_method="CONCAVE")
    except TypeError:
        bpy.ops.uv.pack_islands(rotate=True, margin=0.004)
    bpy.ops.object.mode_set(mode="OBJECT")
    ov_c = uv_overlap(cloth_objs)
log("UV0 overlap body: %d of %d texels (%.3f%%), clothes: %d of %d (%.3f%%)" % (ov_b[0], ov_b[1], 100.0 * ov_b[0] / max(1, ov_b[1]), ov_c[0], ov_c[1], 100.0 * ov_c[0] / max(1, ov_c[1])))

# ------------------------------------------------------------------------------------------------ 8. join + export
for o in [x for x in bpy.context.scene.objects if x is not None]:
    o.select_set(False)
allm = [bm] + [o for _, o, _, _ in PARTS]
for o in allm:
    o.select_set(True)
bpy.context.view_layer.objects.active = bm
bpy.ops.object.join()
bm.name = "BRH_" + VID
bm.data.name = "BRH_" + VID
for p in bm.data.polygons:
    p.use_smooth = True
tris = sum(len(p.vertices) - 2 for p in bm.data.polygons)
slots = [m.name for m in bm.data.materials]
per_slot = {}
for p in bm.data.polygons:
    nm = slots[p.material_index]
    per_slot[nm] = per_slot.get(nm, 0) + len(p.vertices) - 2
log("joined:", len(bm.data.vertices), "verts", tris, "tris; slots", per_slot)
ALL = bm
me = ALL.data
me.update()
VN = [v.normal.copy() for v in me.vertices]
if "brh_nrm" in me.attributes:
    _na = me.attributes["brh_nrm"]
    for _i, _v in enumerate(me.vertices):
        _x = Vector(_na.data[_i].vector)
        if _x.length > 0.5:
            VN[_i] = _x.normalized()
oa = me.attributes.new("brh_orig", "INT", "POINT")
for i in range(len(me.vertices)):
    oa.data[i].value = i
me.normals_split_custom_set_from_vertices(VN)

import brh_post as BP
import importlib
importlib.reload(BP)
# ------------------------------------------------------------------------------------------------ 9. position maps
PMAP = {}
PMAP = {} if FACE_ONLY else PMAP
if not FACE_ONLY:
  PMAP["skin"] = BP.bake_position_map(ALL, lambda s: s == "skin", os.path.join(OUT, "T_BRH_%s_PosSkin.exr" % VID))
  PMAP["cloth"] = BP.bake_position_map(ALL, lambda s: s.startswith("cloth"), os.path.join(OUT, "T_BRH_%s_PosCloth.exr" % VID))
log("position maps:", {k: (v["coverage"], v["boundsMinCm"], v["boundsMaxCm"]) for k, v in PMAP.items()})

# ------------------------------------------------------------------------------------------------ 10. physics spec
bone_sec = BP.bone_section_map(MPAR)
fsec = BP.assign_sections(ALL, bone_sec)
SPEC = BP.physics_spec([ALL], FR, P, V["sex"], mass, fsec=fsec) if not FACE_ONLY else {"bodies": [], "constraints": [], "noCollide": []}
if not FACE_ONLY: json.dump(SPEC, open(os.path.join(OUT, "physics.json"), "w"), indent=1)
if not FACE_ONLY: log("physics: %d bodies %.1f kg, %d constraints, %d no-collide" % (len(SPEC["bodies"]), sum(b["massKg"] for b in SPEC["bodies"]), len(SPEC["constraints"]), len(SPEC["noCollide"])))

# ------------------------------------------------------------------------------------------------ 11. sections, caps, severed limbs
loops, pair_counts = BP.sever_loops(ALL, fsec)
log("section boundary edges:", pair_counts)
FILES = {}
SECINFO = {}
EXPORTS = []  # (fbx path, mesh object): exported at the end in centimetre units (brh_skel.to_centimetres)
for sname in BP.SECTIONS:
    mask = [fs == sname for fs in fsec]
    ob = BP.copy_object_faces(ALL, "BRH_%s_%s" % (VID, sname), mask)
    BP.set_custom_normals_from(ob, "brh_orig", VN)
    if sname == "head":
        FACEINFO["seam_head"] = FX.seam_fade(ob, ALL, fsec, "head", log=log)
    if FACE_ONLY and sname != "head":
        FILES[sname] = ob
        continue
    EXPORTS.append((os.path.join(OUT, "BRH_%s_%s.fbx" % (VID, sname)), ob))
    SECINFO[sname] = {"tris": sum(len(p.vertices) - 2 for p in ob.data.polygons), "slots": [m.name for m in ob.data.materials]}
    FILES[sname] = ob
CAPS = {}
for j, (psec, csec) in BP.SEVER.items():
    if FACE_ONLY and csec != "head":
        continue
    loop = loops.get(j) or []
    if len(loop) < 6:
        log("WARN no cut loop for", j, len(loop))
        continue
    root = BP.SECTION_ROOTS[csec]
    cpts = [ALL.data.vertices[i].co for i, fs in enumerate([None] * 0)]
    # direction proximal -> distal: from the joint toward the distal section's next landmark
    nxt = {"neck_02": "head", "upperarm_l": "lowerarm_l", "lowerarm_l": "hand_l", "hand_l": "middle_01_l", "upperarm_r": "lowerarm_r",
           "lowerarm_r": "hand_r", "hand_r": "middle_01_r", "thigh_l": "calf_l", "calf_l": "foot_l", "foot_l": "ball_l",
           "thigh_r": "calf_r", "calf_r": "foot_r", "foot_r": "ball_r"}[root]
    ndir = (P[nxt] - P[root]).normalized()
    stump, info = BP.build_cap("BRH_%s_cap_%s" % (VID, j), ALL, loop, ndir, None, True, "cap_" + j)
    if not FACE_ONLY:
        EXPORTS.append((os.path.join(OUT, "BRH_%s_cap_%s.fbx" % (VID, j)), stump))
    # severed limb piece: the distal section with every weight outside its own bone chain folded onto its root bone, + limb cap
    keep = BP.subtree(MPAR, root)
    sev = BP.copy_object_faces(ALL, "BRH_%s_%s_sev" % (VID, csec), [fs == csec for fs in fsec])
    BP.set_custom_normals_from(sev, "brh_orig", VN)
    if csec == "head":
        FACEINFO["seam_sev"] = FX.seam_fade(sev, ALL, fsec, "head", log=log)
    BP.fold_weights(sev, keep, root)
    lcap, _ = BP.build_cap("tmpcap", ALL, loop, ndir, {root: 1.0}, False, "cap_" + j)
    for o in [x for x in bpy.context.scene.objects if x is not None]:
        o.select_set(False)
    sev.select_set(True); lcap.select_set(True)
    bpy.context.view_layer.objects.active = sev
    bpy.ops.object.join()
    EXPORTS.append((os.path.join(OUT, "BRH_%s_%s_sev.fbx" % (VID, csec)), sev))
    # landmarks in the cut plane (cm, cap-plane axes: e1 = anterior, e2 = n x e1) for the cross-section texture
    def plane2d(p):
        d = p - info["centroid"]
        return [round(d.dot(info["e1"]) * 100, 2), round(d.dot(info["e2"]) * 100, 2)]
    med = (Vector((0, P[root].y, P[root].z)) - P[root])
    med2 = plane2d(P[root] + (med.normalized() * 0.05 if med.length > 1e-4 else Vector((0, 0, 0)))) if med.length > 1e-4 else None
    CAPS[j] = {"proximal": psec, "distal": csec, "bone": root, "loopVerts": len(loop), "radius_cm": round(info["radius_cm"], 2),
               "poly_cm": info["poly_cm"], "joint2d_cm": plane2d(P[root]), "medialRef2d_cm": med2,
               "normal_ue": [round(info["normal"].x, 4), round(-info["normal"].y, 4), round(info["normal"].z, 4)],
               "stump": "BRH_%s_cap_%s" % (VID, j), "severed": "BRH_%s_%s_sev" % (VID, csec)}
log("caps:", {j: c["loopVerts"] for j, c in CAPS.items()})

# ------------------------------------------------------------------------------------------------ 12. internal anatomy
if not FACE_ONLY:
  import brh_anatomy as BA
  importlib.reload(BA)
  BP.PARENTS = MPAR
  S_an = BA.build(ALL, arm, FR, P, height, V["sex"], fsec)
  anat, tissues = BA.make_mesh("BRH_%s_anatomy" % VID, S_an, ALL, arm, fsec)
  EXPORTS.append((os.path.join(OUT, "BRH_%s_anatomy.fbx" % VID), anat))
  prims = BA.primitives_json(S_an, FR, P, ALL, fsec)
  json.dump({"_doc": "HUMANASSET generated anatomy (design geometry from adult proportions, scaled by stature; CC0). Ellipsoids {center, axes, radii} and capsules {a, b, radius} in UE bone-local reference-pose space (cm) of 'bone' (always a physics-body bone). Tissues: brain cord airway esophagus heart lung liver spleen kidney stomach bowel bladder artery vein bone. Overlaps: the inner / smaller structure wins (e.g. heart inside lung_l, vessels inside organs, brain inside skull).",
             "variant": VID, "structures": prims}, open(os.path.join(OUT, "anatomy_primitives.json"), "w"), indent=1)
  log("anatomy: %d structures -> %d primitives, tissues %s, %d tris" % (len(S_an), len(prims), tissues, sum(len(p.vertices) - 2 for p in anat.data.polygons)))



# ------------------------------------------------------------------------------------------------ 13. export (centimetres)
prims_ok = True
K.to_centimetres(arm, [o for _, o in EXPORTS])
for f, o in EXPORTS:   # W8 FACE: fx_ attributes -> shape keys (cm) on the head + severed head; dropped elsewhere
    if o.name.endswith("_head") or o.name.endswith("_head_sev"):
        FACEINFO.setdefault("shapes", {})[o.name] = FX.attrs_to_shape_keys(o, 100.0, log=log)
        if o.name.endswith("_head"):
            FACEINFO["eyes"] = FX.eye_report(o)
            FACEINFO["sides"] = FX.side_report(o)
            FACEINFO["headVerts"] = len(o.data.vertices)
    else:
        FX.strip_attrs(o)
for f, o in EXPORTS:
    K.export_fbx(f, [arm, o])
log("exported %d FBX (cm units, root scale 1)" % len(EXPORTS))


# joint positions (UE space, cm) of the anatomy bones for the manifest
def to_ue(v):
    return [round(v.x * 100, 2), round(-v.y * 100, 2), round(v.z * 100, 2)]


if FACE_ONLY:
    json.dump({"id": VID, "src": SRCROOT, "face": FACEINFO, "exports": [os.path.basename(f) for f, _ in EXPORTS], "log": LOG}, open(os.path.join(OUT, "face_manifest.json"), "w"), indent=1)
    log("DONE (face only)", OUT)
    sys.exit(0)
man = {"id": VID, "label": V["label"], "sex": V["sex"], "age_years": V["age_years"], "clothing_set": V["clothing_set"],
       "height_cm": round(height * 100, 1), "body_volume_m3": round(vol, 5), "density_kg_m3": DENSITY, "mass_kg": round(mass, 1),
       "bmi": round(bmi, 1), "tris_lod0": tris, "tris_per_slot": per_slot, "materials": TEXMAP, "macros": V["macros"],
       "face_targets": applied, "uv_overlap": {"body": ov_b, "clothes": ov_c}, "sections": SECINFO, "caps": CAPS,
       "position_maps": PMAP, "physics_file": "physics.json", "anatomy": {"tissues": tissues, "primitives": len(prims), "file": "anatomy_primitives.json"}, "weight_macro": V["macros"].get("weight", 0.5),
       "joints_ue_cm": {n: to_ue(FR[n].translation) for n in ORDER if not n.startswith(("ik_",)) and "_in_" not in n},
       "log": LOG}
json.dump(man, open(os.path.join(OUT, "manifest.json"), "w"), indent=1)
if SAVE_BLEND:
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(os.path.expanduser("~/.cache/ue_destruction/wave4/humanasset/scratch"), "BRH_%s.blend" % VID))
log("DONE", OUT)
