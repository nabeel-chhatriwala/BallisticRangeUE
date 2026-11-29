# distances of a dumped MH face (first n_head verts) to the BR head skin, in place (no alignment), above the ring
import json, sys, numpy as np
from scipy.spatial import cKDTree
D = "/mnt/c/Users/confido_employee/ue_scripts/mh"
V, tag = sys.argv[1], sys.argv[2]
br = json.load(open(f"{D}/src/{V}/head_skin.json")); B = np.array(br["verts"])
F = np.array(json.load(open(f"{D}/out/face_{V}_{tag}.json"))["verts"])[:24049]
rz = br["ring_center"][2]
d, _ = cKDTree(B).query(F); sel = F[:, 2] > rz + 1.5
db, _ = cKDTree(F).query(B); selb = B[:, 2] > rz + 1.5
print(f"{tag}: MH->BR above ring median {np.median(d[sel]):.3f} p90 {np.percentile(d[sel],90):.3f} p99 {np.percentile(d[sel],99):.3f} | BR->MH median {np.median(db[selb]):.3f} p90 {np.percentile(db[selb],90):.3f} p99 {np.percentile(db[selb],99):.3f} max {db[selb].max():.2f}")
x = np.concatenate([[1.0], np.eye(3).ravel(), np.zeros(3)]); np.save(f"{D}/out/xf_{V}_{tag}.npy", x)
