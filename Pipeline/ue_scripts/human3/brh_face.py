# brh_face.py - W8 FACE (2026-11-28): facial morph targets for the BRHuman heads (generated fictional adults).
#
# Sources of the shapes (CC0, MakeHuman community asset packs, author Mika Suominen, downloaded 2026-11-28 from
# static.makehumancommunity.org/assets/assetpacks/{faceunits01,visemes02}.html, copies in ./face_targets):
#   faceunits01 = the 52 ARKit face units (Apple ARFaceAnchor.BlendShapeLocation names) as MakeHuman base-mesh targets
#   visemes02   = the 15 Meta / Oculus OVRLipSync visemes (sil PP FF TH DD kk CH SS nn RR aa E I O U)
# They are MakeHuman *targets* (per-vertex offsets on the base mesh incl. the eye / teeth / tongue helper geometry), so
# they apply to every MakeHuman-built body. MPFB 2.0.18's FaceService carries them to the fitted proxies (eyes, brows,
# lashes, teeth, tongue, hair) through the .mhclo vertex correspondence (FaceService.interpolate_targets).
#
# Pipeline trick: shape keys do not survive the build (bmesh helper deletion, subdivision modifier_apply, join, section
# split). So right after the proxies are fitted every shape key is turned into a FLOAT_VECTOR point attribute
# "fx_<name>" = (key - basis) and the keys are removed. Generic attributes survive bmesh round trips, joins and the
# subdivision modifier (vertex-data interpolation), so the final head section still carries the deltas. At export time
# (after brh_skel.to_centimetres, which scales positions but not attributes) the attributes become shape keys again
# (x100 -> cm) and the FBX exporter writes them as blend shapes (UE: morph targets).
# The head / torso seam: deltas fade to 0 over a few edge rings at the vertices the head shares with the torso, so no
# morph can open a crack at the neck seam.
import os, json, math
import bpy

HERE = os.path.dirname(os.path.abspath(__file__))
TDIR = os.path.join(HERE, "face_targets")
PFX = "fx_"

ARKIT = ["browDownLeft", "browDownRight", "browInnerUp", "browOuterUpLeft", "browOuterUpRight", "cheekPuff", "cheekSquintLeft",
         "cheekSquintRight", "eyeBlinkLeft", "eyeBlinkRight", "eyeLookDownLeft", "eyeLookDownRight", "eyeLookInLeft",
         "eyeLookInRight", "eyeLookOutLeft", "eyeLookOutRight", "eyeLookUpLeft", "eyeLookUpRight", "eyeSquintLeft",
         "eyeSquintRight", "eyeWideLeft", "eyeWideRight", "jawForward", "jawLeft", "jawOpen", "jawRight", "mouthClose",
         "mouthDimpleLeft", "mouthDimpleRight", "mouthFrownLeft", "mouthFrownRight", "mouthFunnel", "mouthLeft",
         "mouthLowerDownLeft", "mouthLowerDownRight", "mouthPressLeft", "mouthPressRight", "mouthPucker", "mouthRight",
         "mouthRollLower", "mouthRollUpper", "mouthShrugLower", "mouthShrugUpper", "mouthSmileLeft", "mouthSmileRight",
         "mouthStretchLeft", "mouthStretchRight", "mouthUpperUpLeft", "mouthUpperUpRight", "noseSneerLeft", "noseSneerRight",
         "tongueOut"]
VISEMES = ["viseme_sil", "viseme_PP", "viseme_FF", "viseme_TH", "viseme_DD", "viseme_kk", "viseme_CH", "viseme_SS",
           "viseme_nn", "viseme_RR", "viseme_aa", "viseme_E", "viseme_I", "viseme_O", "viseme_U"]
NAMES = ARKIT + VISEMES


def load_targets(bm, log=print):
    """Load the 52 + 15 targets onto the (baked) MakeHuman base mesh as zero-weight shape keys, then interpolate them
    to every fitted proxy (children of the rig with an .mhclo)."""
    from bl_ext.blender_org.mpfb.services.targetservice import TargetService
    from bl_ext.blender_org.mpfb.services.faceservice import FaceService
    n = 0
    for nm in NAMES:
        sub = "visemes" if nm.startswith("viseme_") else "faceunits"
        p = os.path.join(TDIR, sub, nm + ".target")
        if not os.path.exists(p):
            log("FACE WARN missing target", p)
            continue
        TargetService.load_target(bm, p, weight=0.0, name=nm)
        n += 1
    FaceService.interpolate_targets(bm)
    log("FACE targets loaded on the base mesh:", n)
    return n


def keys_to_attrs(objs, log=print):
    """Shape keys -> fx_<name> point attributes (delta from the basis), then remove the keys."""
    import numpy as np
    tot = {}
    for o in objs:
        if o is None or o.type != "MESH":
            continue
        me = o.data
        sk = me.shape_keys
        if not sk:
            continue
        if len(sk.key_blocks) < 2:   # interpolate_targets adds a Basis even when no shape reached the proxy
            o.shape_key_clear()
            continue
        kb = sk.key_blocks
        n = len(me.vertices)
        b = np.empty(n * 3, dtype=np.float32)
        kb[0].data.foreach_get("co", b)
        cnt = 0
        for k in kb[1:]:
            if k.name not in NAMES:
                log("FACE WARN unexpected shape key", o.name, k.name)
                continue
            c = np.empty(n * 3, dtype=np.float32)
            k.data.foreach_get("co", c)
            d = c - b
            if float(np.abs(d).max()) < 1e-7:
                continue
            a = me.attributes.new(PFX + k.name, "FLOAT_VECTOR", "POINT")
            a.data.foreach_set("vector", d)
            cnt += 1
        o.shape_key_clear()
        tot[o.name] = cnt
    log("FACE deltas -> attributes:", tot)
    return tot


def fx_names(me):
    return [a.name for a in me.attributes if a.name.startswith(PFX)]


def seam_fade(ob, ALL, fsec, section, rings=4, log=print):
    """Multiply every fx_ delta by a falloff that is 0 on the vertices the section shares with other sections (the neck
    seam) and reaches 1 after `rings` edge rings. Also reports the largest delta the seam had before fading."""
    import numpy as np
    me = ob.data
    names = fx_names(me)
    if not names:
        return {}
    other = set()
    for p in ALL.data.polygons:
        if fsec[p.index] != section:
            other.update(p.vertices)
    n = len(me.vertices)
    oi = np.empty(n, dtype=np.int32)
    me.attributes["brh_orig"].data.foreach_get("value", oi)
    seam = [i for i in range(n) if int(oi[i]) in other]
    adj = [[] for _ in range(n)]
    for e in me.edges:
        a, c = e.vertices
        adj[a].append(c)
        adj[c].append(a)
    dist = {i: 0 for i in seam}
    front = list(seam)
    for r in range(1, rings + 1):
        nf = []
        for i in front:
            for j in adj[i]:
                if j not in dist:
                    dist[j] = r
                    nf.append(j)
        front = nf
    w = np.ones(n, dtype=np.float32)
    for i, r in dist.items():
        t = r / float(rings + 1)
        w[i] = t * t * (3.0 - 2.0 * t)   # smoothstep
    worst = (0.0, "")
    sidx = np.array(seam, dtype=np.int64)
    for nm in names:
        d = np.empty(n * 3, dtype=np.float32)
        me.attributes[nm].data.foreach_get("vector", d)
        d = d.reshape(n, 3)
        if len(sidx):
            m = float(np.linalg.norm(d[sidx], axis=1).max())
            if m > worst[0]:
                worst = (m, nm)
        d *= w[:, None]
        me.attributes[nm].data.foreach_set("vector", d.reshape(-1))
    log("FACE seam fade %s: %d seam verts, %d faded, worst seam delta before fade %.2f mm (%s)" %
        (ob.name, len(seam), len(dist), worst[0] * 1000.0, worst[1]))
    return {"seamVerts": len(seam), "faded": len(dist), "worstSeamMm": round(worst[0] * 1000.0, 3), "worstSeamMorph": worst[1]}


def strip_attrs(ob):
    me = ob.data
    for nm in fx_names(me):
        me.attributes.remove(me.attributes[nm])


def attrs_to_shape_keys(ob, scale=100.0, min_cm=0.002, log=print):
    """fx_ attributes -> shape keys (after to_centimetres: the attributes are still in metres -> x scale). Shapes whose
    largest offset is below min_cm are dropped. Returns {name: [verts moved, max cm]}."""
    import numpy as np
    me = ob.data
    names = fx_names(me)
    stats = {}
    if not names:
        return stats
    n = len(me.vertices)
    co = np.empty(n * 3, dtype=np.float32)
    me.vertices.foreach_get("co", co)
    deltas = {}
    for nm in names:
        d = np.empty(n * 3, dtype=np.float32)
        me.attributes[nm].data.foreach_get("vector", d)
        deltas[nm[len(PFX):]] = d * scale
    strip_attrs(ob)
    if ob.data.shape_keys is None:
        ob.shape_key_add(name="Basis", from_mix=False)
    for nm in NAMES:
        d = deltas.get(nm)
        if d is None:
            continue
        mag = np.linalg.norm(d.reshape(n, 3), axis=1)
        mx = float(mag.max())
        if mx < min_cm:
            continue
        k = ob.shape_key_add(name=nm, from_mix=False)
        k.data.foreach_set("co", co + d)
        stats[nm] = [int((mag > 0.01).sum()), round(mx, 3)]
    log("FACE shape keys on %s: %d" % (ob.name, len(stats)))
    return stats


def eye_report(ob, slot="eyes"):
    """Eye centres (UE ref-pose component space, cm) and the rotation each eyeLook* / eyeBlink* morph produces, measured
    on the eye proxy (front-most vertex = pupil). Run AFTER attrs_to_shape_keys (positions in cm, Blender axes:
    -Y forward, +X = the character's left; UE = (x, -y, z))."""
    import numpy as np
    me = ob.data
    slots = [m.name for m in me.materials]
    if slot not in slots or me.shape_keys is None:
        return {}
    si = slots.index(slot)
    vs = set()
    for p in me.polygons:
        if p.material_index == si:
            vs.update(p.vertices)
    vs = sorted(vs)
    co = np.array([me.vertices[i].co[:] for i in vs], dtype=np.float64)
    out = {}
    for side, sel in (("L", co[:, 0] > 0), ("R", co[:, 0] <= 0)):
        if sel.sum() < 8:
            continue
        idx = np.array(vs)[sel]
        pts = co[sel]
        c = (pts.min(axis=0) + pts.max(axis=0)) * 0.5
        front = int(np.argmin(pts[:, 1]))   # most -Y = front (pupil)
        rec = {"centerUE": [round(c[0], 3), round(-c[1], 3), round(c[2], 3)],
               "radiusCm": round(float(np.linalg.norm(pts - c, axis=1).mean()), 3), "morphDeg": {}}
        kb = me.shape_keys.key_blocks
        p0 = pts[front]
        for k in kb[1:]:
            if not k.name.startswith("eyeLook"):
                continue
            p1 = np.array(k.data[int(idx[front])].co[:], dtype=np.float64)
            a, b = p0 - c, p1 - c
            ang = math.degrees(math.acos(max(-1.0, min(1.0, float(a.dot(b) / (np.linalg.norm(a) * np.linalg.norm(b) + 1e-9))))))
            dd = p1 - p0
            if ang > 0.5:
                rec["morphDeg"][k.name] = {"deg": round(ang, 2), "dirUE": [round(dd[0], 3), round(-dd[1], 3), round(dd[2], 3)]}
        out[side] = rec
    return out


def side_report(ob):
    """Which side each Left / Right morph moves (mean UE x of the moved verts; UE +X = the character's left)."""
    import numpy as np
    me = ob.data
    if me.shape_keys is None:
        return {}
    kb = me.shape_keys.key_blocks
    n = len(me.vertices)
    b = np.empty(n * 3, dtype=np.float32)
    kb[0].data.foreach_get("co", b)
    b = b.reshape(n, 3)
    rep = {}
    for k in kb[1:]:
        if not (k.name.endswith("Left") or k.name.endswith("Right")):
            continue
        c = np.empty(n * 3, dtype=np.float32)
        k.data.foreach_get("co", c)
        d = np.linalg.norm(c.reshape(n, 3) - b, axis=1)
        m = d > 0.05
        if m.sum():
            rep[k.name] = round(float((b[m, 0] * d[m]).sum() / d[m].sum()), 2)
    return rep
