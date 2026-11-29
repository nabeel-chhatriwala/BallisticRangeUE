"""Dumped Godot ground-scatter instances that float above the UE terrain (berm-top scatter snapped to Godot heights):
   writes ue/floaters.json {mesh id: [instance indices to remove]} for build_veg2.py.  Threshold: > 4.0 m above the
   landscape (berm crests are ~3.5 m, so berm-face stones stay)."""
import io, contextlib, importlib.util, json, os
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('pu', os.path.join(HERE, 'prep_understory.py'))
pu = importlib.util.module_from_spec(spec)
with contextlib.redirect_stdout(io.StringIO()):
    spec.loader.exec_module(pu)
J = json.load(open(os.path.join(HERE, '..', 'range', 'ue', 'veg.json')))
out = {}
for s in J['species']:
    if s['kind'] != 'ground':
        continue
    a = np.fromfile(os.path.join(HERE, '..', 'range', 'ue', s['file']), dtype='<f4').reshape(-1, 10)
    dz = a[:, 2] - pu.ground_z(a[:, 0], a[:, 1])
    idx = np.nonzero(dz > 400.0)[0]
    if len(idx):
        out[s['id']] = [int(i) for i in idx]
json.dump(out, open(os.path.join(HERE, 'ue', 'floaters.json'), 'w'))
print({k: len(v) for k, v in out.items()}, 'total', sum(len(v) for v in out.values()))
