# W9 MHGEN: neck-seam data per variant from our BR head (the head section starts at the neck cap at neck_02).
# Writes src/<v>/seam.json: robust ring plane (centre, normal), the ordered ring polyline (UE cm, BR component frame),
# the ring height profile h(theta) relative to the plane, and the BR neck albedo (for colour matching).
#   python seam_data.py <variant>...
import json, sys, math, numpy as np

D = "/mnt/c/Users/confido_employee/ue_scripts/mh"
for V in sys.argv[1:]:
    d = json.load(open(f"{D}/src/{V}/head_skin.json"))
    B = np.array(d["verts"]); ring = d["ring"]; R = B[ring]
    keep = np.ones(len(R), bool)
    for _ in range(3):  # robust plane: drop rest-pose spikes of the old v1 heads (|h| > 1 cm)
        c = R[keep].mean(0); _, _, vt = np.linalg.svd(R[keep] - c); n = vt[2]; n = n if n[2] > 0 else -n
        h = (R - c) @ n
        keep = np.abs(h) < 1.0
    # in-plane basis: e1 = forward (+y projected), e2 = n x e1
    e1 = np.array([0, 1.0, 0]) - n * n[1]; e1 /= np.linalg.norm(e1); e2 = np.cross(n, e1)
    P = R[keep]; h = (P - c) @ n
    th = np.arctan2((P - c) @ e2, (P - c) @ e1); rr = np.linalg.norm((P - c) - np.outer(h, n), axis=1)
    o = np.argsort(th)
    prof = {"theta": th[o].tolist(), "h": h[o].tolist(), "r": rr[o].tolist()}
    out = {"variant": V, "bone": "neck_02", "center": c.tolist(), "normal": n.tolist(), "e1": e1.tolist(), "e2": e2.tolist(),
           "ring": P[o].tolist(), "n_ring": int(keep.sum()), "dropped_spikes": int((~keep).sum()), "profile": prof,
           "h_range_cm": [float(h.min()), float(h.max())], "r_range_cm": [float(rr.min()), float(rr.max())],
           "neck_albedo": d.get("neck_albedo")}
    json.dump(out, open(f"{D}/src/{V}/seam.json", "w"), indent=1)
    print(V, "ring", int(keep.sum()), "dropped", int((~keep).sum()), "c", np.round(c, 2), "n", np.round(n, 3), "r", np.round([rr.min(), rr.max()], 2))
