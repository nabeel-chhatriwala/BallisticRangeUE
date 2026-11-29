"""veg.bin (Godot MultiMesh buffers, 16 floats/instance) + dumped grass MultiMeshes -> UE instance buffers.
  ~/ai-video/venv/bin/python -I prep_veg.py
Writes ue/veg.json (species list, counts, files) and ue/veg_<id>.f32 = N x 10 float32 (loc cm xyz, quat xyzw, scale xyz).
Species mapping = range_world.gd _build_vegetation: manifest assets by kind (manifest order), variant % count."""
import json, os
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
BR = '/mnt/c/Users/confido_employee/BallisticRange/range'
OUT = os.path.join(HERE, 'ue')
M = np.array([[0, 0, -1], [1, 0, 0], [0, 1, 0]], float)
P = np.array([[1, 0, 0], [0, 0, 1], [0, 1, 0]], float)


def quats(R):
    """batched rotation matrices (N,3,3) -> quaternions (N,4) xyzw (Shepperd)."""
    N = R.shape[0]
    q = np.zeros((N, 4))
    tr = R[:, 0, 0] + R[:, 1, 1] + R[:, 2, 2]
    c0 = tr > 0
    s = np.sqrt(np.maximum(tr[c0] + 1.0, 1e-12)) * 2
    q[c0, 3] = 0.25 * s
    q[c0, 0] = (R[c0, 2, 1] - R[c0, 1, 2]) / s
    q[c0, 1] = (R[c0, 0, 2] - R[c0, 2, 0]) / s
    q[c0, 2] = (R[c0, 1, 0] - R[c0, 0, 1]) / s
    rest = ~c0
    for i in range(3):
        j, k = (i + 1) % 3, (i + 2) % 3
        ci = rest & (R[:, i, i] >= R[:, j, j]) & (R[:, i, i] >= R[:, k, k])
        rest = rest & ~ci
        s = np.sqrt(np.maximum(1.0 + R[ci, i, i] - R[ci, j, j] - R[ci, k, k], 1e-12)) * 2
        q[ci, 3] = (R[ci, k, j] - R[ci, j, k]) / s
        q[ci, i] = 0.25 * s
        q[ci, j] = (R[ci, j, i] + R[ci, i, j]) / s
        q[ci, k] = (R[ci, k, i] + R[ci, i, k]) / s
    return q / np.linalg.norm(q, axis=1, keepdims=True)


def convert(B, o):
    """B (N,3,3) Godot basis acting on column vectors, o (N,3) -> (N,10) UE loc/quat/scale for glTF-imported meshes."""
    T = M[None] @ B @ P[None]
    sc = np.linalg.norm(T, axis=1)                 # column norms
    R = T / sc[:, None, :]
    q = quats(R)
    loc = 100.0 * (o @ M.T)
    return np.hstack([loc, q, sc]).astype('<f4')


def from_rows(r):
    """Godot MultiMesh 3x4 row-major [B | o] (N,12) -> B (N,3,3), o (N,3)."""
    B = np.stack([r[:, 0:3], r[:, 4:7], r[:, 8:11]], axis=1)
    o = r[:, [3, 7, 11]]
    return B, o


def main():
    os.makedirs(OUT, exist_ok=True)
    L = json.load(open(BR + '/data/layout.json'))
    man = json.load(open(BR + '/models/veg/veg_manifest.json'))
    by_kind = {}
    for a in man['assets']:
        by_kind.setdefault(a['kind'], []).append(a)
    veg = L['veg']
    buf = np.fromfile(BR + '/data/veg.bin', dtype='<f4').reshape(-1, 16)
    per = {}
    for g in veg['groups']:
        cls = g['cls']
        if cls in ('lawn', 'meadow'):
            continue
        lst = by_kind.get(cls, [])
        if not lst:
            continue
        a = lst[int(g['variant']) % len(lst)]
        per.setdefault(a['id'], []).append(buf[g['start']:g['start'] + g['count']])
    out = {'species': []}
    for a in man['assets']:
        if a['id'] not in per:
            continue
        rows = np.concatenate(per[a['id']])
        B, o = from_rows(rows[:, :12])
        x = convert(B, o)
        fn = 'veg_%s.f32' % a['id']
        x.tofile(os.path.join(OUT, fn))
        d = np.hypot(o[:, 0], o[:, 2] - 1.2)
        out['species'].append({'id': a['id'], 'kind': a['kind'], 'count': int(len(x)), 'file': fn, 'height_m': a.get('height_m'),
                               'within_500m': int((d < 500).sum()), 'within_2km': int((d < 2000).sum())})
        print(a['id'], a['kind'], len(x), 'near500', int((d < 500).sum()))
    # grass clumps (dumped from the built Godot scene: y already re-snapped to the height field)
    mm = json.load(open(os.path.join(HERE, 'dump', 'mm.json')))
    mmb = np.fromfile(os.path.join(HERE, 'dump', 'mm.f32'), dtype='<f4').reshape(-1, 12)
    grass = {}
    for e in mm:
        if e['cat'] != 'Grass':
            continue
        xs = mmb[e['offset']:e['offset'] + e['count']]
        grass.setdefault(e['mesh'], []).append(xs)
    for mesh, chunks in grass.items():
        xs = np.concatenate(chunks)
        B = np.stack([xs[:, 0:3], xs[:, 3:6], xs[:, 6:9]], axis=2)     # columns -> matrix
        x = convert(B, xs[:, 9:12])
        x = x[np.abs(x[:, :3]).sum(axis=1) > 1.0]
        fn = 'grass_%s.f32' % mesh
        x.tofile(os.path.join(OUT, fn))
        out['species'].append({'id': mesh, 'kind': 'grass', 'count': int(len(x)), 'file': fn})
        print('grass', mesh, len(x))
    # near ground detail (RangeGround: dense lawn clumps, rosettes, pebbles, brass, scanned cover, rocks/litter)
    ground = {}
    for e in mm:
        if e['cat'] != 'GroundDetail':
            continue
        g = ground.setdefault(e['mesh'], {'chunks': [], 'vis': 0.0, 'shadow': 0})
        g['chunks'].append(mmb[e['offset']:e['offset'] + e['count']])
        g['vis'] = max(g['vis'], float(e.get('vis_end') or 0.0))
        g['shadow'] = max(g['shadow'], int(e.get('shadow') or 0))
    for mesh, g in ground.items():
        xs = np.concatenate(g['chunks'])
        B = np.stack([xs[:, 0:3], xs[:, 3:6], xs[:, 6:9]], axis=2)
        x = convert(B, xs[:, 9:12])
        x = x[np.abs(x[:, :3]).sum(axis=1) > 1.0]    # unused MultiMesh slots are identity transforms at the origin
        fn = 'ground_%s.f32' % mesh
        x.tofile(os.path.join(OUT, fn))
        out['species'].append({'id': mesh, 'kind': 'ground', 'count': int(len(x)), 'file': fn, 'vis': g['vis'], 'shadow': g['shadow']})
    print('ground meshes', len(ground), 'instances', sum(sum(len(c) for c in g['chunks']) for g in ground.values()))
    json.dump(out, open(os.path.join(OUT, 'veg.json'), 'w'), indent=1)
    # self-check: identity -> yaw 90
    print('check', convert(np.eye(3)[None], np.zeros((1, 3))))


if __name__ == '__main__':
    main()
