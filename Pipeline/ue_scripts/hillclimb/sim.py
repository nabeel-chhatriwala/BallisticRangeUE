"""sim.py -- offline preview of a LUT grade on a bench dir (HC_GRADE). Exact display-space function, so it predicts what the
UE colour-grading LUT will do (the LUT is applied to the tonemapped image). Used to pre-select LUT candidates before rendering.
  sim.py <bench_dir> <spec.json|inline-json> [out_dir]   -> per-shot score after the grade (+ writes graded PNGs to out_dir)
"""
import json, os, sys
import numpy as np
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import lut, hc

if __name__ == '__main__':
    d, sp = sys.argv[1], sys.argv[2]
    spec = json.load(open(sp)) if os.path.exists(sp) else json.loads(sp)
    out = sys.argv[3] if len(sys.argv) > 3 else os.path.join('/tmp/claude-1000/-home-confido-employee/77f0cc4d-3784-492f-8e8c-4666779f9cc4/scratchpad', 'sim')
    os.makedirs(out, exist_ok=True)
    for sh in hc.SHOTS:
        p = os.path.join(d, sh + '.png')
        if not os.path.exists(p):
            continue
        a = np.asarray(Image.open(p).convert('RGB'), dtype=np.float64) / 255.0
        Image.fromarray((lut.grade(a, spec) * 255 + 0.5).astype(np.uint8)).save(os.path.join(out, sh + '.png'))
    hc.score_dir(out)
