"""Godot dump (dump/*.json, mm.f32) -> UE-ready placement JSON (ue/structures.json).
Run: ~/ai-video/venv/bin/python -I convert.py
Godot: x right, y up, downrange -z (metres). UE: X = -z*100, Y = x*100, Z = y*100 (cm, left-handed, Z up).
Imported glTF assets are baked by Interchange as (x, z, y)*100 in asset space, so a Godot placement (basis B, origin o)
of a glTF root becomes the UE actor transform  T_lin = M B P,  t = 100 M o  with
M = [[0,0,-1],[1,0,0],[0,1,0]] (Godot world -> UE world, det -1) and P = [[1,0,0],[0,0,1],[0,1,0]] (UE asset -> glTF).
Identity placement = UE yaw +90 deg; Godot yaw t (rad) = UE yaw 90 - deg(t).
"""
import json, os, sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
DUMP = os.path.join(HERE, 'dump')
OUT = os.path.join(HERE, 'ue')
M = np.array([[0, 0, -1], [1, 0, 0], [0, 1, 0]], float)
P = np.array([[1, 0, 0], [0, 0, 1], [0, 1, 0]], float)


def quat_from_R(R):
    """unit quaternion (x, y, z, w) of a proper rotation matrix acting on column vectors."""
    t = np.trace(R)
    if t > 0:
        s = np.sqrt(t + 1.0) * 2
        w = 0.25 * s; x = (R[2, 1] - R[1, 2]) / s; y = (R[0, 2] - R[2, 0]) / s; z = (R[1, 0] - R[0, 1]) / s
    elif R[0, 0] > R[1, 1] and R[0, 0] > R[2, 2]:
        s = np.sqrt(1.0 + R[0, 0] - R[1, 1] - R[2, 2]) * 2
        w = (R[2, 1] - R[1, 2]) / s; x = 0.25 * s; y = (R[0, 1] + R[1, 0]) / s; z = (R[0, 2] + R[2, 0]) / s
    elif R[1, 1] > R[2, 2]:
        s = np.sqrt(1.0 + R[1, 1] - R[0, 0] - R[2, 2]) * 2
        w = (R[0, 2] - R[2, 0]) / s; x = (R[0, 1] + R[1, 0]) / s; y = 0.25 * s; z = (R[1, 2] + R[2, 1]) / s
    else:
        s = np.sqrt(1.0 + R[2, 2] - R[0, 0] - R[1, 1]) * 2
        w = (R[1, 0] - R[0, 1]) / s; x = (R[0, 2] + R[2, 0]) / s; y = (R[1, 2] + R[2, 1]) / s; z = 0.25 * s
    q = np.array([x, y, z, w]); return q / np.linalg.norm(q)


def g_basis(xf):
    """12 floats (basis columns x, y, z, origin) -> (B 3x3 acting on column vectors, o)."""
    a = np.asarray(xf, float)
    B = np.stack([a[0:3], a[3:6], a[6:9]], axis=1)
    return B, a[9:12]


def ue_xf(xf, asset_space=True):
    """Godot placement -> UE [loc(3), quat(4), scale(3)] for a glTF-imported asset (asset_space) or for a UE-native
    object whose local axes are already UE axes (asset_space False: T_lin = M B M^T)."""
    B, o = g_basis(xf)
    T = M @ B @ (P if asset_space else M.T)
    sc = np.linalg.norm(T, axis=0)
    R = T / sc
    if np.linalg.det(R) < 0:          # mirrored placement: flip one axis into the scale
        R[:, 0] *= -1; sc[0] *= -1
    q = quat_from_R(R)
    loc = 100.0 * (M @ o)
    return [round(float(v), 4) for v in loc] + [float(v) for v in q] + [round(float(v), 6) for v in sc]


def model_folder(res):
    """res://range/models/<sub>/<name>.glb|gltf -> /Game/Imported/Range/Models/<sub>/<name>"""
    rel = res.replace('res://range/models/', '')
    d, f = os.path.split(rel)
    return '/Game/Imported/Range/Models/' + d + '/' + os.path.splitext(f)[0]


def main():
    os.makedirs(OUT, exist_ok=True)
    places = json.load(open(os.path.join(DUMP, 'places.json')))
    out = {'glb': [], 'labels': [], 'mm': [], 'targets': [], 'decals': []}
    for p in places:
        if not p.get('visible', True):
            continue
        cat = p['cat']
        bb = p.get('aabb') or []
        ue_bb = [-bb[5] * 100, bb[0] * 100, bb[1] * 100, -bb[2] * 100, bb[3] * 100, bb[4] * 100] if bb else None
        out['glb'].append({'folder': model_folder(p['file']), 'nodes': p.get('nodes'), 'xf': ue_xf(p['xf']),
                           'cat': cat, 'name': p['name'], 'alb': p.get('alb', 1.0), 'vis': p.get('vis'), 'aabb_ue': ue_bb})
    for l in json.load(open(os.path.join(DUMP, 'labels.json'))):
        B, o = g_basis(l['xf'])
        r, u, f = B[:, 0], B[:, 1], B[:, 2]          # reading dir, up, facing (Godot)
        s = float(np.linalg.norm(u))
        X = M @ f; Y = -(M @ r); Z = M @ u            # TextRender: faces +X, reads along -Y, up +Z (see notes)
        R = np.stack([X / np.linalg.norm(X), Y / np.linalg.norm(Y), Z / np.linalg.norm(Z)], axis=1)
        out['labels'].append({'text': l['text'], 'loc': [float(v) for v in 100.0 * (M @ o)], 'quat': [float(v) for v in quat_from_R(R)],
                              'world_size': float(l['font_size'] * l['pixel_size'] * 100.0 * s), 'color': l['modulate'], 'cat': l['cat']})
    mm = json.load(open(os.path.join(DUMP, 'mm.json')))
    buf = np.fromfile(os.path.join(DUMP, 'mm.f32'), dtype='<f4').reshape(-1, 12)
    for e in mm:
        if e['cat'] in ('GroundDetail', 'Grass'):
            continue
        xs = buf[e['offset']:e['offset'] + e['count']]
        out['mm'].append({'mesh': e['mesh'], 'cat': e['cat'], 'xf': [ue_xf(x) for x in xs]})
    for t in json.load(open(os.path.join(DUMP, 'targets.json'))):
        c = np.array(t['center'], float)
        out['targets'].append({'id': t['id'], 'center_ue': [float(v) for v in 100.0 * (M @ c)], 'xf': ue_xf(t['xf'], False)})
    for d in json.load(open(os.path.join(DUMP, 'decals.json'))):
        out['decals'].append({'tex': d['tex'], 'xf': ue_xf(d['xf'], False), 'size': d['size'], 'modulate': d['modulate'], 'cat': d['cat']})
    json.dump(out, open(os.path.join(OUT, 'structures.json'), 'w'))
    print('glb', len(out['glb']), 'labels', len(out['labels']), 'mm', len(out['mm']), 'targets', len(out['targets']), 'decals', len(out['decals']))
    # sanity: identity -> yaw +90 (quat z = sin 45)
    print('identity ->', ue_xf([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0]))


if __name__ == '__main__':
    main()
