# W9 NECK (MHGen): MetaHuman face neck seam for m02 / f02 / m04h after the torso collar-drag fix.
#  1. re-snap the face's open neck edge to the FIXED BR torso ring (ue_scripts/neck/src/<v>/seam.json: MHGEN's seam
#     plane, ring profile of the fixed torso; same plane cut / 3 mm below + 1.2 mm inside tuck / 2 cm falloff as
#     ue_scripts/mh/seam_trim.py, whose helpers are reused unchanged);
#  2. re-weight the seam band to the BR skin weights: the face's lower neck was skinned to 'head' + FACIAL_* joints,
#     the BR torso edge to neck_01 / neck_02 / head (MakeHuman), so the two edges slid 0.5-2 cm apart in the idle pose
#     (holes, steps, a jagged line). Vertices up to band_lo above the ring take the BR weights (k-nearest BR skin
#     vertices of the torso + head sections, inverse-distance), blended back to the face's own weights by band_hi.
# args: ue_scripts/neck/out/args_seam.json
#   {"variants": ["m02", ...], "dest": "scratch" | "inplace", "band_lo": 0.5, "band_hi": 3.5, "dry": false}
import json, math, os, sys
sys.path.insert(0, r"C:\Users\confido_employee\ue_scripts\mh")
import unreal
import seam_trim as ST
OUT = r"C:\Users\confido_employee\ue_scripts\neck\out"
SRC = r"C:\Users\confido_employee\ue_scripts\neck\src"
A = json.load(open(os.path.join(OUT, "args_seam.json")))
EAL = unreal.EditorAssetLibrary
GS = unreal.GeometryScript_AssetUtils
Q = unreal.GeometryScript_MeshQueries
ED = unreal.GeometryScript_MeshEdits
L = unreal.GeometryScript_List
BW = unreal.GeometryScript_BoneWeights if hasattr(unreal, "GeometryScript_BoneWeights") else unreal.GeometryScript_MeshBoneWeights
LOG = []


def note(*a):
    s = " ".join(str(x) for x in a); LOG.append(s); unreal.log("BRNECK " + s)


class Grid:
    def __init__(self, pts, cell=1.5):
        self.c = cell; self.p = pts; self.g = {}
        for i, p in enumerate(pts):
            self.g.setdefault(self.key(p), []).append(i)

    def key(self, p):
        return (int(math.floor(p[0] / self.c)), int(math.floor(p[1] / self.c)), int(math.floor(p[2] / self.c)))

    def knn(self, q, k=4):
        kx, ky, kz = self.key(q)
        for rad in (1, 2, 3, 5):
            cand = []
            for dx in range(-rad, rad + 1):
                for dy in range(-rad, rad + 1):
                    for dz in range(-rad, rad + 1):
                        cand += self.g.get((kx + dx, ky + dy, kz + dz), [])
            if len(cand) >= k:
                break
        ds = sorted((sum((self.p[i][j] - q[j]) ** 2 for j in range(3)), i) for i in cand)
        return ds[:k]


class TriSampler:
    """closest point on the BR skin triangles (torso / head sections) -> barycentric blend of the vertex weights, so a
    face vertex lying on the BR surface is skinned like that surface."""
    def __init__(self, parts, cell=2.0):
        self.c = cell; self.T = []; self.g = {}
        for part in parts:
            Vs = part["verts"]; Ws = part["w"]
            for t in part["tris"]:
                A, B, C = Vs[t[0]], Vs[t[1]], Vs[t[2]]
                k = len(self.T)
                self.T.append((part["tag"], A, B, C, Ws[t[0]], Ws[t[1]], Ws[t[2]]))
                lo = [min(A[j], B[j], C[j]) for j in range(3)]; hi = [max(A[j], B[j], C[j]) for j in range(3)]
                for x in range(int(math.floor(lo[0] / cell)), int(math.floor(hi[0] / cell)) + 1):
                    for y in range(int(math.floor(lo[1] / cell)), int(math.floor(hi[1] / cell)) + 1):
                        for z in range(int(math.floor(lo[2] / cell)), int(math.floor(hi[2] / cell)) + 1):
                            self.g.setdefault((x, y, z), []).append(k)

    @staticmethod
    def closest(p, a, b, c):
        # Ericson, Real-Time Collision Detection 5.1.5
        def sub(u, v): return [u[0] - v[0], u[1] - v[1], u[2] - v[2]]
        def dot(u, v): return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]
        ab = sub(b, a); ac = sub(c, a); ap = sub(p, a)
        d1 = dot(ab, ap); d2 = dot(ac, ap)
        if d1 <= 0 and d2 <= 0: return (1.0, 0.0, 0.0)
        bp = sub(p, b); d3 = dot(ab, bp); d4 = dot(ac, bp)
        if d3 >= 0 and d4 <= d3: return (0.0, 1.0, 0.0)
        vc = d1 * d4 - d3 * d2
        if vc <= 0 and d1 >= 0 and d3 <= 0:
            v = d1 / (d1 - d3); return (1 - v, v, 0.0)
        cp = sub(p, c); d5 = dot(ab, cp); d6 = dot(ac, cp)
        if d6 >= 0 and d5 <= d6: return (0.0, 0.0, 1.0)
        vb = d5 * d2 - d1 * d6
        if vb <= 0 and d2 >= 0 and d6 <= 0:
            w = d2 / (d2 - d6); return (1 - w, 0.0, w)
        va = d3 * d6 - d5 * d4
        if va <= 0 and (d4 - d3) >= 0 and (d5 - d6) >= 0:
            w = (d4 - d3) / ((d4 - d3) + (d5 - d6)); return (0.0, 1 - w, w)
        den = 1.0 / (va + vb + vc); v = vb * den; w = vc * den
        return (1 - v - w, v, w)

    def weights(self, p, tags=None):
        kx, ky, kz = (int(math.floor(p[j] / self.c)) for j in range(3))
        best = None
        for rad in (1, 2, 3):
            seen = set()
            for dx in range(-rad, rad + 1):
                for dy in range(-rad, rad + 1):
                    for dz in range(-rad, rad + 1):
                        for k in self.g.get((kx + dx, ky + dy, kz + dz), []):
                            if k in seen: continue
                            seen.add(k)
                            tag, A, B, C, wa, wb, wc = self.T[k]
                            if tags and tag not in tags: continue
                            l = self.closest(p, A, B, C)
                            q = [l[0] * A[j] + l[1] * B[j] + l[2] * C[j] for j in range(3)]
                            d2 = sum((q[j] - p[j]) ** 2 for j in range(3))
                            if best is None or d2 < best[0]:
                                best = (d2, l, wa, wb, wc)
            if best is not None:
                break
        if best is None:
            return None, 99.0
        d2, l, wa, wb, wc = best
        acc = {}
        for lam, ws in zip(l, (wa, wb, wc)):
            for b, w in ws:
                acc[b] = acc.get(b, 0.0) + lam * w
        tot = sum(acc.values()) or 1.0
        return {b: v / tot for b, v in acc.items()}, math.sqrt(d2)


def br_weights_at(grid, W, q):
    nb = grid.knn(q, 4)
    acc = {}; tot = 0.0
    for d2, i in nb:
        wt = 1.0 / (d2 + 0.04)  # (2 mm)^2 regulariser
        tot += wt
        for b, w in W[i]:
            acc[b] = acc.get(b, 0.0) + wt * w
    return {b: v / tot for b, v in acc.items()}, math.sqrt(nb[0][0]) if nb else 99.0


def process(skm, V, seam, grid, BRW, dry=False, band_lo=0.5, band_hi=3.5, falloff_cm=2.0, tuck_h_cm=0.3, tuck_r_cm=0.12):
    sub = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
    nl = sub.get_lod_count(skm)
    c = seam["center"]; n = seam["normal"]; e1 = seam["e1"]; e2 = seam["e2"]
    prof = ST._profile_fn(seam)
    zdir = unreal.Vector(-n[0], -n[1], -n[2])
    frame = unreal.GeometryScript_Transform.make_transform_from_z_axis(unreal.Vector(*c), zdir)
    rep = []
    for li in range(nl):
        dm = unreal.DynamicMesh()
        ro = unreal.GeometryScriptCopyMeshFromAssetOptions(); ro.apply_build_settings = False
        rl = unreal.GeometryScriptMeshReadLOD(); rl.lod_index = li
        dm = ST._pick(GS.copy_mesh_from_skeletal_mesh(skm, dm, ro, rl), unreal.DynamicMesh)
        nv0 = Q.get_vertex_count(dm)
        po = unreal.GeometryScriptMeshPlaneCutOptions(); po.fill_holes = False; po.fill_spans = False
        unreal.GeometryScript_MeshBooleans.apply_mesh_plane_cut(dm, frame, po)
        unreal.GeometryScript_MeshRepair.remove_unused_vertices(dm)
        P = [[v.x, v.y, v.z] for v in L.convert_vector_list_to_array(ST._pick(Q.get_all_vertex_positions(dm, False), unreal.GeometryScriptVectorList))]
        T = [[t.x, t.y, t.z] for t in L.convert_triangle_list_to_array(ST._pick(Q.get_all_triangle_indices(dm, False), unreal.GeometryScriptTriangleList))]
        ec = {}
        for t in T:
            for a_, b_ in ((t[0], t[1]), (t[1], t[2]), (t[2], t[0])):
                key = (min(a_, b_), max(a_, b_)); ec[key] = ec.get(key, 0) + 1
        bv = {v for (a_, b_), k in ec.items() if k == 1 for v in (a_, b_)}

        def hth(p):
            d = [p[j] - c[j] for j in range(3)]
            h = sum(d[j] * n[j] for j in range(3)); x = sum(d[j] * e1[j] for j in range(3)); y = sum(d[j] * e2[j] for j in range(3))
            return h, math.atan2(y, x)
        snaps = {}
        for v in bv:
            h, t_ = hth(P[v])
            if abs(h) > 1.2:
                continue
            hr, rr = prof(t_); hr -= tuck_h_cm; rr -= tuck_r_cm
            q = [c[j] + hr * n[j] + rr * (math.cos(t_) * e1[j] + math.sin(t_) * e2[j]) for j in range(3)]
            snaps[v] = [q[j] - P[v][j] for j in range(3)]
        moves = dict(snaps)
        sv = list(snaps.keys())
        for v in range(len(P)):
            if v in snaps or not sv:
                continue
            h, _ = hth(P[v])
            if h > falloff_cm or h < -0.5:
                continue
            nb = min(sv, key=lambda s_: sum((P[s_][j] - P[v][j]) ** 2 for j in range(3)))
            if sum((P[nb][j] - P[v][j]) ** 2 for j in range(3)) > (falloff_cm * 2.0) ** 2:
                continue
            w = max(0.0, 1.0 - h / falloff_cm); w = w * w * (3 - 2 * w)
            moves[v] = [snaps[nb][j] * w for j in range(3)]
        NP = [[P[v][j] + (moves[v][j] if v in moves else 0.0) for j in range(3)] for v in range(len(P))]
        # --- re-weight the seam band
        r_ = BW.get_all_bones_info(dm)
        infos = r_[1] if isinstance(r_, tuple) else r_
        names = [str(b.name) for b in infos]; idx = {nm: i for i, nm in enumerate(names)}
        prof_w = unreal.GeometryScriptBoneWeightProfile()
        nre = 0; dmax = 0.0; missing = set(); sample = None
        NEWW = {}
        used = {v for t in T for v in t}
        for v in range(len(NP)):
            if v not in used:
                continue
            h, t_ = hth(NP[v])
            hr, _ = prof(t_)
            hrel = h - hr
            if hrel >= band_hi:
                continue
            s = 1.0 if hrel <= band_lo else 1.0 - (hrel - band_lo) / (band_hi - band_lo)
            s = s * s * (3 - 2 * s)
            brw, dist = br_weights_at(grid, BRW, NP[v]); dmax = max(dmax, dist)
            r2 = BW.get_vertex_bone_weights(dm, v, prof_w)
            cur = []
            for x in (r2 if isinstance(r2, tuple) else (r2,)):
                if isinstance(x, (list, unreal.Array)):
                    cur = [(w.bone_index, w.weight) for w in x]
            acc = {}
            for bi, w in cur:
                acc[bi] = acc.get(bi, 0.0) + (1.0 - s) * w
            for b, w in brw.items():
                if b not in idx:
                    missing.add(b); continue
                acc[idx[b]] = acc.get(idx[b], 0.0) + s * w
            items = sorted(acc.items(), key=lambda x: -x[1])[:8]
            tot = sum(w for _, w in items) or 1.0
            items = [(bi, w / tot) for bi, w in items if w / tot > 0.002]
            tot = sum(w for _, w in items) or 1.0
            NEWW[v] = [(bi, w / tot) for bi, w in items]
            nre += 1
            if sample is None and s > 0.99:
                sample = {"v": v, "hrel": round(hrel, 2), "mh": [(names[bi], round(w, 3)) for bi, w in cur if w > 0][:6], "new": [(names[bi], round(w, 3)) for bi, w in NEWW[v]][:6]}
        mx = max((math.sqrt(sum(x * x for x in m)) for m in snaps.values()), default=0.0)
        info = {"lod": li, "verts_in": nv0, "verts_cut": len(P), "seam_verts": len(snaps), "blended": len(moves) - len(snaps), "max_snap_cm": round(mx, 3),
                "reweighted": nre, "max_br_dist_cm": round(dmax, 2), "missing_bones": sorted(missing), "sample": sample}
        rep.append(info); note(V, "lod", li, json.dumps(info))
        if dry:
            continue
        for v, m in moves.items():
            ED.set_vertex_position(dm, v, unreal.Vector(*NP[v]), False)
        for v, ws in NEWW.items():
            arr = [unreal.GeometryScriptBoneWeight(bone_index=bi, weight=w) for bi, w in ws]
            BW.set_vertex_bone_weights(dm, v, arr, prof_w)
        wo = unreal.GeometryScriptCopyMeshToAssetOptions()
        wo.enable_recompute_normals = True; wo.enable_recompute_tangents = True
        wo.replace_materials = False; wo.use_original_vertex_order = False; wo.remap_bone_indices_to_match_asset = True
        wl = unreal.GeometryScriptMeshWriteLOD(); wl.lod_index = li
        GS.copy_mesh_to_skeletal_mesh(dm, skm, wo, wl)
    return rep


def _interp_periodic(xs, ys, x):
    k = len(xs)
    for i in range(k):
        x0 = xs[i]; x1 = xs[(i + 1) % k] + (2 * math.pi if i == k - 1 else 0.0)
        xx = x if x >= x0 else x + 2 * math.pi
        if x0 <= xx <= x1:
            a = (xx - x0) / max(1e-9, x1 - x0)
            return ys[i] + a * (ys[(i + 1) % k] - ys[i])
    return ys[0]


def process_outside(skm, V, seam, grid, BRW, dry=False, falloff_cm=2.0, off_cm=0.15, band_hi=3.5, tess=0, edge_cm=0.05):
    """MetaHuman band OUTSIDE the BR skin: the face's lower neck is stretched down to a smooth edge h_edge(theta) below
    every point of the torso's zig-zag open neck edge and laid 1.5 mm over the BR skin surface (radius table r_t) up to
    h_top(theta) (top of the torso's teeth), blended back to the face's own surface over falloff_cm; the BR skin weights
    are used up to h_top + 0.3 cm and blended back to the face's own weights by h_top + band_hi. The visible seam is then
    the face's smooth edge lying on the torso skin; the torso's zig-zag edge is hidden under it, and both move with the
    same skin weights."""
    sub = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
    nl = sub.get_lod_count(skm)
    c = seam["center"]; n = seam["normal"]; e1 = seam["e1"]; e2 = seam["e2"]
    O = seam["outside"]; TH = O["theta"]; HE = O["h_edge"]; HT = O["h_top"]; HG = O["h_grid"]; RT = O["r_t"]
    nth = len(TH)

    def bin_of(t):
        x = (t - TH[0]) / (2 * math.pi) * nth
        i0 = int(math.floor(x)) % nth; f = x - math.floor(x)
        return i0, (i0 + 1) % nth, f

    def prof(arr, t):
        i0, i1, f = bin_of(t)
        return arr[i0] * (1 - f) + arr[i1] * f

    def r_t(t, h):
        i0, i1, f = bin_of(t)
        y = (h - HG[0]) / (HG[1] - HG[0]); y = max(0.0, min(len(HG) - 1.001, y)); j0 = int(y); g = y - j0
        a = RT[i0][j0] * (1 - g) + RT[i0][j0 + 1] * g; b = RT[i1][j0] * (1 - g) + RT[i1][j0 + 1] * g
        return a * (1 - f) + b * f

    def cyl(p):
        d = [p[j] - c[j] for j in range(3)]
        h = sum(d[j] * n[j] for j in range(3)); x = sum(d[j] * e1[j] for j in range(3)); y = sum(d[j] * e2[j] for j in range(3))
        return h, math.atan2(y, x), math.hypot(x, y)
    rep = []
    for li in range(nl):
        dm = unreal.DynamicMesh()
        ro = unreal.GeometryScriptCopyMeshFromAssetOptions(); ro.apply_build_settings = False
        rl = unreal.GeometryScriptMeshReadLOD(); rl.lod_index = li
        dm = ST._pick(GS.copy_mesh_from_skeletal_mesh(skm, dm, ro, rl), unreal.DynamicMesh)
        P = [[v.x, v.y, v.z] for v in L.convert_vector_list_to_array(ST._pick(Q.get_all_vertex_positions(dm, False), unreal.GeometryScriptVectorList))]
        T = [[t.x, t.y, t.z] for t in L.convert_triangle_list_to_array(ST._pick(Q.get_all_triangle_indices(dm, False), unreal.GeometryScriptTriangleList))]
        ntri0 = len(T)
        if tess > 0:
            # densify the face's neck band first (its rows can be 1.5 cm apart, and a long chord over the bending BR skin
            # opens a sliver at the edge); the tessellator interpolates UVs, normals and skin weights
            def inband(p):
                h, t_, r = cyl(p)
                return h < prof(HT, t_) + falloff_cm and abs(r - r_t(t_, h)) < 2.0
            flag = {}
            sel = []
            for ti in range(len(T)):
                tv = T[ti]
                if all(flag.setdefault(v, inband(P[v])) for v in tv):
                    sel.append(ti)
            il = unreal.GeometryScriptIndexList()
            il = ST._pick(L.convert_array_to_index_list(sel, unreal.GeometryScriptIndexType.TRIANGLE), unreal.GeometryScriptIndexList) if False else None
            try:
                r_il = L.convert_array_to_index_list(sel, unreal.GeometryScriptIndexType.TRIANGLE)
                il = r_il if isinstance(r_il, unreal.GeometryScriptIndexList) else ST._pick(r_il, unreal.GeometryScriptIndexList)
            except Exception as e:
                note(V, "index list", e)
            r_sel = unreal.GeometryScript_MeshSelection.convert_index_list_to_mesh_selection(dm, il, unreal.GeometryScriptMeshSelectionType.TRIANGLES)
            msel = r_sel if isinstance(r_sel, unreal.GeometryScriptMeshSelection) else ST._pick(r_sel, unreal.GeometryScriptMeshSelection)
            topt = unreal.GeometryScriptSelectiveTessellateOptions()
            unreal.GeometryScript_MeshSubdivide.apply_selective_tessellation(dm, msel, topt, tess)
            # the tessellator keeps the skin weights but drops the bone attributes (skeleton): copy them back from a
            # fresh read of the same LOD (same bone order, so the weight indices stay valid)
            src_ = unreal.DynamicMesh()
            src_ = ST._pick(GS.copy_mesh_from_skeletal_mesh(skm, src_, ro, rl), unreal.DynamicMesh)
            cbo = unreal.GeometryScriptCopyBonesFromMeshOptions()
            try:
                cbo.set_editor_property("remap_target_bone_weights", False)
            except Exception:
                pass
            BW.copy_bones_from_mesh(src_, dm, cbo)
            P = [[v.x, v.y, v.z] for v in L.convert_vector_list_to_array(ST._pick(Q.get_all_vertex_positions(dm, False), unreal.GeometryScriptVectorList))]
            T = [[t.x, t.y, t.z] for t in L.convert_triangle_list_to_array(ST._pick(Q.get_all_triangle_indices(dm, False), unreal.GeometryScriptTriangleList))]
            pw_ = unreal.GeometryScriptBoneWeightProfile(); empty = 0
            for v in {v for t in T for v in t}:
                r3 = BW.get_vertex_bone_weights(dm, v, pw_)
                ws3 = [x for x in (r3 if isinstance(r3, tuple) else (r3,)) if isinstance(x, (list, unreal.Array))]
                if not ws3 or not any(w.weight > 0 for w in ws3[0]):
                    empty += 1
            note(V, "lod", li, "tessellated %d band tris -> %d -> %d tris; verts without weights %d" % (len(sel), ntri0, len(T), empty))
        used = {v for t in T for v in t}
        ec = {}
        for t in T:
            for a_, b_ in ((t[0], t[1]), (t[1], t[2]), (t[2], t[0])):
                key = (min(a_, b_), max(a_, b_)); ec[key] = ec.get(key, 0) + 1
        # the face's open neck edge only (not the mouth / throat interior opening just above it): on the neck tube
        bv = [v for v in {v for (a_, b_), k in ec.items() if k == 1 for v in (a_, b_)} if abs(cyl(P[v])[0]) < 2.5 and abs(cyl(P[v])[2] - r_t(cyl(P[v])[1], cyl(P[v])[0])) < 1.5]
        bth = sorted((cyl(P[v])[1], cyl(P[v])[0]) for v in bv)
        bxs = [x for x, _ in bth]; bys = [y for _, y in bth]
        NP = {}; SW = {}
        mx_move = 0.0
        for v in used:
            h, t_, r = cyl(P[v])
            top = prof(HT, t_) + falloff_cm
            if h >= top:
                continue
            # only the neck tube: vertices within 1 cm of the BR skin radius (fade to 2 cm); the jaw underside and the
            # chin stay where they are
            dr = abs(r - r_t(t_, h))
            g = 1.0 if dr <= 1.0 else max(0.0, 1.0 - (dr - 1.0))
            if g <= 0.0:
                continue
            g = g * g * (3 - 2 * g)
            hb = _interp_periodic(bxs, bys, t_)
            he = prof(HE, t_)
            hh = max(h, hb)
            h2 = he + (hh - hb) * (top - he) / (top - hb) if top - hb > 0.05 else h
            h2 = h + g * (h2 - h)
            ht = prof(HT, t_)
            sp = 1.0 if h2 <= ht else max(0.0, 1.0 - (h2 - ht) / falloff_cm)
            sp = g * sp * sp * (3 - 2 * sp)
            # edge_cm over the BR skin at the very edge (thin lip), off_cm from 1.2 cm up (room for
            # the torso surface bulging between the face's coarser band rows when the neck bends)
            dd = max(0.0, min(1.0, (h2 - he) / 1.2)); offv = edge_cm + (off_cm - edge_cm) * dd * dd * (3 - 2 * dd)
            r2 = r + sp * (r_t(t_, h2) + offv - r)
            q = [c[j] + h2 * n[j] + r2 * (math.cos(t_) * e1[j] + math.sin(t_) * e2[j]) for j in range(3)]
            mx_move = max(mx_move, math.sqrt(sum((q[j] - P[v][j]) ** 2 for j in range(3))))
            NP[v] = q
            hw = h2 - (ht + 0.3)
            sw = 1.0 if hw <= 0 else max(0.0, 1.0 - hw / band_hi)
            SW[v] = g * sw * sw * (3 - 2 * sw)
        for v in used:
            if v in SW:
                continue
            h, t_, r = cyl(P[v])
            hw = h - (prof(HT, t_) + 0.3)
            dr = abs(r - r_t(t_, h))
            g = 1.0 if dr <= 1.0 else max(0.0, 1.0 - (dr - 1.0))
            if hw < band_hi and g > 0:
                sw = max(0.0, 1.0 - hw / band_hi); SW[v] = g * g * (3 - 2 * g) * sw * sw * (3 - 2 * sw)
        r_ = BW.get_all_bones_info(dm)
        infos = r_[1] if isinstance(r_, tuple) else r_
        names = [str(b.name) for b in infos]; idx = {nm: i for i, nm in enumerate(names)}
        prof_w = unreal.GeometryScriptBoneWeightProfile()
        NEWW = {}; dmax = 0.0
        for v, s in SW.items():
            if s <= 0.001:
                continue
            pos = NP.get(v, P[v])
            hh_, tt_, _ = cyl(pos)
            ring_h = ST._profile_fn(seam)(tt_)[0]
            # on / below the torso's open edge the face lies on the TORSO: take its skinning; above it, torso + head
            brw, dist = TRIS.weights(pos, ("torso",) if hh_ <= ring_h + 0.2 else None)
            if brw is None:
                brw, dist = br_weights_at(grid, BRW, pos)
            dmax = max(dmax, dist)
            r2 = BW.get_vertex_bone_weights(dm, v, prof_w)
            cur = []
            for x in (r2 if isinstance(r2, tuple) else (r2,)):
                if isinstance(x, (list, unreal.Array)):
                    cur = [(w.bone_index, w.weight) for w in x if w.weight > 0]
            acc = {}
            for bi, w in cur:
                acc[bi] = acc.get(bi, 0.0) + (1.0 - s) * w
            for b, w in brw.items():
                if b in idx:
                    acc[idx[b]] = acc.get(idx[b], 0.0) + s * w
            items = sorted(acc.items(), key=lambda x: -x[1])[:8]
            tot = sum(w for _, w in items) or 1.0
            items = [(bi, w / tot) for bi, w in items if w / tot > 0.002]
            tot = sum(w for _, w in items) or 1.0
            NEWW[v] = [(bi, w / tot) for bi, w in items]
        info = {"lod": li, "verts": len(used), "boundary": len(bv), "boundary_h": [round(min(bys), 2), round(max(bys), 2)] if bys else None,
                "tris": len(T), "moved": len(NP), "max_move_cm": round(mx_move, 2), "reweighted": len(NEWW), "max_br_dist_cm": round(dmax, 2)}
        rep.append(info); note(V, "outside lod", li, json.dumps(info))
        if dry:
            continue
        for v, q in NP.items():
            ED.set_vertex_position(dm, v, unreal.Vector(*q), False)
        for v, ws in NEWW.items():
            BW.set_vertex_bone_weights(dm, v, [unreal.GeometryScriptBoneWeight(bone_index=bi, weight=w) for bi, w in ws], prof_w)
        wo = unreal.GeometryScriptCopyMeshToAssetOptions()
        wo.enable_recompute_normals = True; wo.enable_recompute_tangents = True
        wo.replace_materials = False; wo.use_original_vertex_order = False; wo.remap_bone_indices_to_match_asset = True
        wl = unreal.GeometryScriptMeshWriteLOD(); wl.lod_index = li
        GS.copy_mesh_to_skeletal_mesh(dm, skm, wo, wl)
    return rep


report = {}
for V in A["variants"]:
    src = "/Game/BRHumanMH/%s/MH_%s/Face/SKM_MHC_%s_FaceMesh" % (V, V, V)
    if A.get("dest", "scratch") == "scratch":
        dst = "/Game/BRHumanNeck/%s/SKM_MHC_%s_FaceMesh" % (V, V)
        # the scratch folder must be empty (remove its files from disk first: deleting a face whose groom bindings are
        # loaded crashed HairStrandsCore)
        if EAL.does_asset_exist(dst):
            note(V, "scratch face exists - clean MHGen Content/BRHumanNeck/%s first" % V); continue
        skm = EAL.duplicate_asset(src, dst)
    else:
        dst = src
        skm = unreal.load_asset(src)
    seam = json.load(open(os.path.join(SRC, V, "seam.json")))
    bw = json.load(open(os.path.join(SRC, V, "br_neck_weights.json")))["points"]
    grid = Grid([p["p"] for p in bw]); BRW = [p["w"] for p in bw]
    TRIS = TriSampler(json.load(open(os.path.join(SRC, V, "br_neck_tris.json")))["parts"])
    if A.get("mode", "inside") == "outside":
        rep = process_outside(skm, V, seam, grid, BRW, dry=A.get("dry", False), off_cm=A.get("off_cm", 0.15), band_hi=A.get("band_hi", 3.5), tess=A.get("tess", 0), edge_cm=A.get("edge_cm", 0.05))
    else:
        rep = process(skm, V, seam, grid, BRW, dry=A.get("dry", False), band_lo=A.get("band_lo", 0.5), band_hi=A.get("band_hi", 3.5))
    if not A.get("dry", False):
        old = EAL.get_metadata_tag(skm, "BRMH_SeamTrim") or ""
        EAL.set_metadata_tag(skm, "BRMH_SeamTrim", (old + " | W9 NECK %s: seam to the fixed torso ring + BR weights in the seam band" % A.get("mode", "inside")).strip(" |"))
        EAL.save_loaded_asset(skm, False)
    sub = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
    report[V] = {"dest": dst, "lods": rep, "verts_after": [sub.get_num_verts(skm, i) for i in range(sub.get_lod_count(skm))]}
json.dump({"report": report, "log": LOG}, open(os.path.join(OUT, "neck_seam_%s.json" % A.get("tag", "x")), "w"), indent=1)
note("DONE")
