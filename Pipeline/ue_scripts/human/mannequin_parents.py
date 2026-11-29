# Infer the parent of every SK_Mannequin bone from the dumped world/local ref transforms (W_child = W_parent * L_child).
# Writes ue_assets_human/ref/mannequin_skeleton.json: ordered list {name, parent, world_t(cm), world_q(x,y,z,w), local_t, local_q} in UE space.
import json, numpy as np, sys
REF = '/mnt/c/Users/confido_employee/ue_assets_human/ref/'
d = json.load(open(REF + 'mannequin_ref.json'))
def qmul(a, b):
    ax, ay, az, aw = a; bx, by, bz, bw = b
    return np.array([aw*bx + ax*bw + ay*bz - az*by, aw*by - ax*bz + ay*bw + az*bx, aw*bz + ax*by - ay*bx + az*bw, aw*bw - ax*bx - ay*by - az*bz])
def qrot(q, v):
    u = np.array(q[:3]); w = q[3]
    return 2*np.dot(u, v)*u + (w*w - np.dot(u, u))*np.array(v) + 2*w*np.cross(u, v)
bones = d['bones']; out = []
for i, b in enumerate(bones):
    W = b['world']; Lc = b['local']
    best = None
    for j in range(i):
        p = bones[j]['world']
        t = qrot(p['q'], Lc['t']) + np.array(p['t'])
        q = qmul(p['q'], Lc['q'])
        dt = np.linalg.norm(t - np.array(W['t'])); dq = 1 - abs(np.dot(q, W['q']))
        err = dt + 100*dq
        if best is None or err < best[0]: best = (err, bones[j]['name'])
    par = '' if i == 0 else best[1]
    if i and best[0] > 0.05: print('WARN', b['name'], best)
    out.append({'name': b['name'], 'parent': par, 'world_t': W['t'], 'world_q': W['q'], 'local_t': Lc['t'], 'local_q': Lc['q']})
json.dump({'bones': out}, open(REF + 'mannequin_skeleton.json', 'w'), indent=1)
# fixups for ambiguous identity transforms at the origin (known UE5 hierarchy)
FIX = {"ik_hand_gun": "ik_hand_root", "ik_foot_l": "ik_foot_root", "ik_foot_r": "ik_foot_root"}
for b in out:
    if b["name"] in FIX: b["parent"] = FIX[b["name"]]
json.dump({"bones": out}, open(REF + "mannequin_skeleton.json", "w"), indent=1)
for b in out: print(b['name'], '<-', b['parent'])
