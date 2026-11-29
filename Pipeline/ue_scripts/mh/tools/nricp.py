# W9 MHGEN: non-rigid registration of the MetaHuman archetype head (MH topology) onto OUR BR (MakeHuman) head skin.
# Output = MH-topology target vertices (in the MH frame of the input face dump) for FitStateToTargetVertices, i.e. the
# parametric face model is then fitted to a shape that follows the BR head (the model's own regularisation keeps it a
# plausible MetaHuman face). blend w in [0,1] scales the BR displacement (0 = archetype, 1 = full conform).
#   python nricp.py <variant> <face_dump_tag> <out_tag> [w=1.0] [n_head=24049]
import json, sys, numpy as np
import scipy.sparse as sp
import scipy.sparse.linalg as spla
from scipy.spatial import cKDTree

D = "/mnt/c/Users/confido_employee/ue_scripts/mh"
V, tag, otag = sys.argv[1], sys.argv[2], sys.argv[3]
W = float(sys.argv[4]) if len(sys.argv) > 4 else 1.0
NH = 24049
br = json.load(open(f"{D}/src/{V}/head_skin.json"))
B = np.array(br["verts"]); BT = np.array(br["tris"])
import os
_fp = f"{D}/out/face_{V}_{tag}.json"
if not os.path.exists(_fp) and tag == "A0":
    _fp = f"{D}/src/archetype_face_A0.json"
f = json.load(open(_fp))
F = np.array(f["verts"]); FT = np.array(f["tris"]).reshape(-1, 3)
H = F[:NH]
HT = FT[np.all(FT < NH, axis=1)]
x = np.load(f"{D}/out/xf_{V}_{tag}.npy"); s, R, t = x[0], x[1:10].reshape(3, 3), x[10:13]
Hb = (s * (R @ H.T)).T + t  # MH head in the BR frame (similarity)


def vnormals(P, T):
    n = np.cross(P[T[:, 1]] - P[T[:, 0]], P[T[:, 2]] - P[T[:, 0]])
    vn = np.zeros_like(P)
    for k in range(3):
        np.add.at(vn, T[:, k], n)
    l = np.linalg.norm(vn, axis=1, keepdims=True); l[l == 0] = 1
    return vn / l


# orient normals outward: both meshes' winding may be flipped; fix by checking the top-of-head normal points +z
def outward(P, T):
    n = vnormals(P, T)
    top = np.argmax(P[:, 2])
    return n if n[top, 2] > 0 else -n


BN = outward(B, BT)
# uniform graph laplacian of the MH head
E = np.concatenate([HT[:, [0, 1]], HT[:, [1, 2]], HT[:, [2, 0]]])
E = np.unique(np.sort(E, 1), axis=0)
n = len(H)
A = sp.coo_matrix((np.ones(len(E)), (E[:, 0], E[:, 1])), shape=(n, n))
A = (A + A.T).tocsr(); A.data[:] = 1
deg = np.array(A.sum(1)).ravel()
L = sp.diags(deg) - A
ring_z = br["ring_center"][2]
_seam = json.load(open(f"{D}/src/{V}/seam.json"))
RC = np.array(_seam["center"]); RN = np.array(_seam["normal"])
BH = (B - RC) @ RN  # BR verts: height above the robust neck-ring plane
treeB = cKDTree(B)
# feature regions of the archetype (MH frame): lips and eyelid openings keep the MetaHuman shape (weak data term);
# their placement follows the surrounding fit through the Laplacian. Archetype: mouth slit ~(0, 11.0, 152.7),
# eyeballs at FACIAL_L/R_Eye (+-3.0, 9.0, 160.6) -> lid openings ~1.0 cm in front.
def soft(c, r, floor):
    q = ((H - np.array(c)) / np.array(r)) ** 2
    d = np.sqrt(q.sum(1))
    t = np.clip((d - 1.0) / 0.6, 0, 1)
    return floor + (1 - floor) * t * t * (3 - 2 * t)
FEAT = soft([0, 11.0, 152.7], [3.1, 3.0, 1.5], 0.03) * soft([3.0, 10.0, 160.6], [1.9, 1.6, 1.3], 0.08) * soft([-3.0, 10.0, 160.6], [1.9, 1.6, 1.3], 0.08)
if "--nofeat" in sys.argv:
    FEAT[:] = 1.0
X = Hb.copy()
OLDSET = not V.endswith("h")  # low-poly v1 heads (4k verts): stronger smoothing + MetaHuman nose
if OLDSET:
    FEAT *= soft([0, 13.0, 156.5], [1.8, 2.5, 2.2], 0.35)
LAMS = [50.0, 20.0, 8.0, 5.0, 4.0] if OLDSET else [50.0, 20.0, 8.0, 3.0, 1.5]
for it, lam in enumerate(LAMS):
    XN = outward(X, HT)
    d, j = treeB.query(X)
    # project onto the tangent plane of the nearest BR vertex (point-to-plane closest point)
    q = B[j]; nb = BN[j]
    proj = X - ((X - q) * nb).sum(1, keepdims=True) * nb
    XH = (X - RC) @ RN
    band = (XH > -3.0) & (XH < 6.0)  # neck band: pull the MetaHuman neck onto the BR neck from farther away (shoulder flaps)
    ok = (((d < 2.5) | (band & (d < 7.0))) & ((XN * nb).sum(1) > (0.5 - 0.75 * band)) & (XH > -3.0) & (BH[j] > np.where(band, -0.8, 0.05)))
    w = ok.astype(float) * FEAT
    # minimise sum w|x - proj|^2 + lam |L (x - X0)|^2  (X0 = current), solved per coordinate
    M = sp.diags(w) + lam * (L.T @ L)
    rhs = w[:, None] * proj + lam * (L.T @ (L @ X))
    Xn = np.column_stack([spla.spsolve(M.tocsc(), rhs[:, k]) for k in range(3)])
    X = Xn
    print(f"it {it} lam {lam} valid {ok.sum()} median d {np.median(d[ok]):.3f} p90 {np.percentile(d[ok], 90):.3f}")
d, _ = treeB.query(X)
okf = X[:, 2] > ring_z + 1
print("final dist above ring: median %.3f p90 %.3f p99 %.3f" % (np.median(d[okf]), np.percentile(d[okf], 90), np.percentile(d[okf], 99)))
# blend and map back to the MH frame
Xb = Hb + W * (X - Hb)
Xm = (np.linalg.inv(R) @ ((Xb - t) / s).T).T
out = F.copy(); out[:NH] = Xm
json.dump({"verts": out.tolist(), "tris": f["tris"], "w": W, "src": tag, "n_head": NH}, open(f"{D}/out/face_{V}_{otag}.json", "w"))
json.dump({"head": Xm.tolist(), "head_br": Xb.tolist()}, open(f"{D}/out/target_{V}_{otag}.json", "w"))
np.save(f"{D}/out/xf_{V}_{otag}.npy", x)
print("wrote", f"face_{V}_{otag}.json", "target verts", len(Xm))
