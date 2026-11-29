# W9 MHGEN: trim a MetaHuman face SKM at the BR neck seam (all LODs) - GeometryScript, in place on the given asset.
# The MetaHuman face mesh is a bust (neck + shoulders + upper chest). Every triangle whose centroid lies below the BR
# neck-cap ring (src/<v>/seam.json: robust ring plane + ordered ring polyline at neck_02, BR component frame) is removed;
# the new boundary is snapped onto the BR ring (closest point on the ring polyline) and the snap offset is blended out
# over FALLOFF_CM above it, so the MetaHuman neck meets the BR torso's open neck boundary edge to edge.
import json, math, os, sys
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal, mhlib
from mhlib import note, guard

GS = unreal.GeometryScript_AssetUtils
Q = unreal.GeometryScript_MeshQueries
ED = unreal.GeometryScript_MeshEdits
L = unreal.GeometryScript_List


def _ring_fn(seam, offset):
    c = seam["center"]; n = seam["normal"]; e1 = seam["e1"]; e2 = seam["e2"]
    th = seam["profile"]["theta"]; hh = seam["profile"]["h"]
    pts = [(th[i], hh[i]) for i in range(len(th))]

    def h_at(t):  # periodic linear interpolation of the ring height over theta
        k = len(pts)
        for i in range(k):
            t0, h0 = pts[i]; t1, h1 = pts[(i + 1) % k]
            if i == k - 1:
                t1 += 2 * math.pi
            tt = t if t >= t0 else t + 2 * math.pi
            if t0 <= tt <= t1:
                a = (tt - t0) / max(1e-6, t1 - t0)
                return h0 + a * (h1 - h0)
        return hh[0]

    def rel(p):
        d = [p[0] - c[0], p[1] - c[1], p[2] - c[2]]
        h = d[0] * n[0] + d[1] * n[1] + d[2] * n[2]
        x = d[0] * e1[0] + d[1] * e1[1] + d[2] * e1[2]
        y = d[0] * e2[0] + d[1] * e2[1] + d[2] * e2[2]
        t = math.atan2(y, x)
        return h - h_at(t) - offset, math.hypot(x, y)
    return rel


def _pick(r, typ):
    if isinstance(r, typ):
        return r
    if isinstance(r, tuple):
        for x in r:
            if isinstance(x, typ):
                return x
    raise TypeError("no %s in %r" % (typ.__name__, r))


def _closest_on_ring(ring, p):
    best = None
    k = len(ring)
    for i in range(k):
        a = ring[i]; b = ring[(i + 1) % k]
        ab = [b[j] - a[j] for j in range(3)]; ap = [p[j] - a[j] for j in range(3)]
        den = sum(x * x for x in ab) or 1e-9
        t = max(0.0, min(1.0, sum(ab[j] * ap[j] for j in range(3)) / den))
        q = [a[j] + t * ab[j] for j in range(3)]
        d2 = sum((p[j] - q[j]) ** 2 for j in range(3))
        if best is None or d2 < best[0]:
            best = (d2, q)
    return best[1], math.sqrt(best[0])


def _profile_fn(seam):
    th = seam["profile"]["theta"]; hh = seam["profile"]["h"]; rr = seam["profile"]["r"]
    k = len(th)

    def at(t):
        for i in range(k):
            t0 = th[i]; t1 = th[(i + 1) % k] + (2 * math.pi if i == k - 1 else 0.0)
            tt = t if t >= t0 else t + 2 * math.pi
            if t0 <= tt <= t1:
                a = (tt - t0) / max(1e-6, t1 - t0)
                return hh[i] + a * (hh[(i + 1) % k] - hh[i]), rr[i] + a * (rr[(i + 1) % k] - rr[i])
        return hh[0], rr[0]
    return at


def trim(skm, seam, falloff_cm=2.0, lods=None, dry=False, mode="recompute", tuck_h_cm=0.3, tuck_r_cm=0.12, **_):
    """Plane cut at the robust BR ring plane (clean boundary on the plane), then every new boundary vertex is moved onto
    the BR ring (height h(theta) along the ring normal + radius r(theta)), the move blended out over falloff_cm above.
    Normals/tangents recomputed by the SKM build (a raw GeometryScript round trip splits every corner: 5x vertices)."""
    sub = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
    nl = sub.get_lod_count(skm)
    c = seam["center"]; n = seam["normal"]; e1 = seam["e1"]; e2 = seam["e2"]
    prof = _profile_fn(seam)
    rep = {"lods": nl, "morphs_before": len(skm.get_all_morph_target_names()), "per_lod": []}
    frame = unreal.Transform()
    # cut frame: origin on the ring plane, +Z = -normal so the discarded positive side is BELOW the ring
    zdir = unreal.Vector(-n[0], -n[1], -n[2])
    frame = unreal.GeometryScript_Transform.make_transform_from_z_axis(unreal.Vector(*c), zdir) if hasattr(unreal, "GeometryScript_Transform") else frame
    for li in (lods if lods is not None else range(nl)):
        dm = unreal.DynamicMesh()
        ro = unreal.GeometryScriptCopyMeshFromAssetOptions(); ro.apply_build_settings = False
        rl = unreal.GeometryScriptMeshReadLOD(); rl.lod_index = li
        dm = _pick(GS.copy_mesh_from_skeletal_mesh(skm, dm, ro, rl), unreal.DynamicMesh)
        nv0 = Q.get_vertex_count(dm)
        po = unreal.GeometryScriptMeshPlaneCutOptions(); po.fill_holes = False; po.fill_spans = False
        unreal.GeometryScript_MeshBooleans.apply_mesh_plane_cut(dm, frame, po)
        unreal.GeometryScript_MeshRepair.remove_unused_vertices(dm)
        P = [[v.x, v.y, v.z] for v in L.convert_vector_list_to_array(_pick(Q.get_all_vertex_positions(dm, False), unreal.GeometryScriptVectorList))]
        T = [[t.x, t.y, t.z] for t in L.convert_triangle_list_to_array(_pick(Q.get_all_triangle_indices(dm, False), unreal.GeometryScriptTriangleList))]
        hmin = min(sum((p[j] - c[j]) * n[j] for j in range(3)) for p in P) if P else 0
        # boundary edges -> boundary vertices on the cut (|h| small)
        ec = {}
        for t in T:
            for a_, b_ in ((t[0], t[1]), (t[1], t[2]), (t[2], t[0])):
                key = (min(a_, b_), max(a_, b_)); ec[key] = ec.get(key, 0) + 1
        bv = set()
        for (a_, b_), cnt in ec.items():
            if cnt == 1:
                bv.add(a_); bv.add(b_)
        snaps = {}
        for v in bv:
            p = P[v]
            d = [p[j] - c[j] for j in range(3)]
            h = sum(d[j] * n[j] for j in range(3))
            if abs(h) > 1.2:  # an open boundary that is not on the cut (eye / mouth openings): leave it
                continue
            x = sum(d[j] * e1[j] for j in range(3)); y = sum(d[j] * e2[j] for j in range(3))
            t_ = math.atan2(y, x); hr, rr = prof(t_)
            # tuck: the MetaHuman edge ends 3 mm below / 1.2 mm inside the BR ring, so the BR torso's open neck edge always
            # overlaps it (no hairline gap where the 86-vertex ring zig-zags between MetaHuman boundary vertices)
            hr -= tuck_h_cm; rr -= tuck_r_cm
            q = [c[j] + hr * n[j] + rr * (math.cos(t_) * e1[j] + math.sin(t_) * e2[j]) for j in range(3)]
            snaps[v] = [q[j] - p[j] for j in range(3)]
        moves = dict(snaps)
        if snaps and falloff_cm > 0:
            sv = list(snaps.keys())
            for v in range(len(P)):
                if v in snaps:
                    continue
                h = sum((P[v][j] - c[j]) * n[j] for j in range(3))
                if h > falloff_cm or h < -0.5:
                    continue
                nb = min(sv, key=lambda s_: sum((P[s_][j] - P[v][j]) ** 2 for j in range(3)))
                if sum((P[nb][j] - P[v][j]) ** 2 for j in range(3)) > (falloff_cm * 2.0) ** 2:
                    continue
                w = max(0.0, 1.0 - h / falloff_cm); w = w * w * (3 - 2 * w)
                moves[v] = [snaps[nb][j] * w for j in range(3)]
        mx = max((math.sqrt(sum(x * x for x in m)) for m in snaps.values()), default=0.0)
        info = {"lod": li, "verts_in": nv0, "verts_cut": len(P), "tris_cut": len(T), "seam_verts": len(snaps),
                "blended": len(moves) - len(snaps), "max_snap_cm": round(mx, 3), "min_h_after_cut": round(hmin, 3)}
        rep["per_lod"].append(info)
        note("seam lod %d" % li, **info)
        if dry:
            continue
        for v, m in moves.items():
            ED.set_vertex_position(dm, v, unreal.Vector(P[v][0] + m[0], P[v][1] + m[1], P[v][2] + m[2]), False)
        wo = unreal.GeometryScriptCopyMeshToAssetOptions()
        wo.enable_recompute_normals = (mode == "recompute")
        wo.enable_recompute_tangents = (mode == "recompute")
        wo.replace_materials = False
        wo.use_original_vertex_order = False
        wo.remap_bone_indices_to_match_asset = True
        wl = unreal.GeometryScriptMeshWriteLOD(); wl.lod_index = li
        out = GS.copy_mesh_to_skeletal_mesh(dm, skm, wo, wl)
        note("write lod %d" % li, outcome=str(out)[-40:])
    rep["morphs_after"] = len(skm.get_all_morph_target_names())
    rep["verts_after"] = [sub.get_num_verts(skm, i) for i in range(sub.get_lod_count(skm))]
    ud = skm.get_editor_property("asset_user_data")
    rep["user_data"] = [x.get_class().get_name() for x in ud] if ud else []
    return rep


if __name__ == "__main__":
    # dev test: trim a copy of the archetype face with the m01h seam moved into the archetype (MetaHuman) frame
    mhlib.set_result_file("seam_trim_dev.txt")
    EAL = unreal.EditorAssetLibrary
    dst = "/Game/BRHumanMH/_dev/SKM_FaceTrimTest"
    if EAL.does_asset_exist(dst):
        EAL.delete_asset(dst)
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    skm = tools.duplicate_asset("SKM_FaceTrimTest", "/Game/BRHumanMH/_dev", unreal.load_asset("/MetaHumanCharacter/Face/SKM_Face"))
    note("dup", ok=skm is not None)
    seam = json.load(open(r"C:\Users\confido_employee\ue_scripts\mh\src\m01h\seam.json"))
    d = [-0.61, -0.912 - 3.10, 138.18 - 164.77]
    seam["center"] = [seam["center"][j] + d[j] for j in range(3)]
    seam["ring"] = [[p[j] + d[j] for j in range(3)] for p in seam["ring"]]
    rep = trim(skm, seam)
    note("report", **rep)
    EAL.save_loaded_asset(skm, False)
    note("DONE")
