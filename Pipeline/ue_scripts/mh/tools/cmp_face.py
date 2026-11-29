# W9 MHGEN: compare a conformed MetaHuman face (dumped by conform*.py) with the BR head skin: similarity ICP + error stats.
import json, sys, numpy as np
from scipy.spatial import cKDTree
V, tag = sys.argv[1], sys.argv[2]
D = "/mnt/c/Users/confido_employee/ue_scripts/mh"
br = json.load(open(f"{D}/src/{V}/head_skin.json"))
B = np.array(br["verts"]); 
import os
_fp = f"{D}/out/face_{V}_{tag}.json"
if not os.path.exists(_fp) and tag == "A0":
    _fp = f"{D}/src/archetype_face_A0.json"
f = json.load(open(_fp))
F = np.array(f["verts"])
NH = int(sys.argv[3]) if len(sys.argv) > 3 else 24049
H = F[:NH]
print("BR bbox", B.min(0).round(2), B.max(0).round(2), "size", (B.max(0)-B.min(0)).round(2))
print("MH head bbox", H.min(0).round(2), H.max(0).round(2), "size", (H.max(0)-H.min(0)).round(2))
# restrict BR to the face/head region above the ring (hair cap excluded automatically: skin only)
ring_z = br["ring_center"][2]
tree = cKDTree(B)
def umeyama(X, Y, scale=True):
    mx, my = X.mean(0), Y.mean(0); Xc, Yc = X-mx, Y-my
    C = Yc.T @ Xc / len(X); U, S, Vt = np.linalg.svd(C); d = np.sign(np.linalg.det(U @ Vt))
    Dm = np.diag([1, 1, d]); R = U @ Dm @ Vt
    s = (S * np.diag(Dm)).sum() / (Xc**2).sum() * len(X) if scale else 1.0
    s = (S*np.diag(Dm)).sum() / ((Xc**2).sum()/len(X)) if scale else 1.0
    t = my - s * R @ mx
    return s, R, t
# init: align by bbox centres of the upper head (z above eyes-6cm)
s, R, t = 1.0, np.eye(3), np.zeros(3)
# coarse: translate MH so that its eye-level centroid matches BR's
eyeB = (np.array(br["eyes"]["L"]["center"]) + np.array(br["eyes"]["R"]["center"])) / 2
bones = f.get("bones", {})
if "FACIAL_L_Eye" in bones:
    eyeM = (np.array(bones["FACIAL_L_Eye"][:3]) + np.array(bones["FACIAL_R_Eye"][:3])) / 2
    t = eyeB - eyeM
# ICP on the head region only (the MH mesh is a bust): MH verts above eye level - 8 cm, BR verts above the ring + 2 cm
eyeMz = eyeM[2] if "FACIAL_L_Eye" in bones else H[:, 2].max() - 12
hsel = H[:, 2] > eyeMz - 8.0
Bh = B[B[:, 2] > ring_z + 2.0]
treeh = cKDTree(Bh)
for it in range(60):
    X = (s * (R @ H[hsel].T)).T + t
    d, j = treeh.query(X)
    m = d < np.percentile(d, 90)
    s, R, t = umeyama(H[hsel][m], Bh[j[m]], scale=(it > 10))
X = (s * (R @ H.T)).T + t
d, j = tree.query(X)
# reverse: BR -> MH distances (coverage), face region only (z above the ring + 3cm)
tm = cKDTree(X); db, _ = tm.query(B)
sel = B[:, 2] > ring_z + 3
print(f"ICP scale {s:.4f} transl {t.round(2)} rotdeg {np.degrees(np.arccos(np.clip((np.trace(R)-1)/2,-1,1))):.2f}")
print("MH->BR dist cm: median %.3f p90 %.3f p99 %.3f max %.2f" % (np.median(d), np.percentile(d, 90), np.percentile(d, 99), d.max()))
print("BR->MH dist cm (above ring+3): median %.3f p90 %.3f p99 %.3f" % (np.median(db[sel]), np.percentile(db[sel], 90), np.percentile(db[sel], 99)))
np.save(f"{D}/out/xf_{V}_{tag}.npy", np.concatenate([[s], R.ravel(), t]))
