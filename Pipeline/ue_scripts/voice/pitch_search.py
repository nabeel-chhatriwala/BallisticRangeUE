"""W8 VOICE: per-voice playback pitch factors (resampling = F0 and formants together, like a different vocal-tract size) that
make the designed voices more distinct. WavLM-SV centroids of every voice's verbal lines at factors 0.90..1.10; picks the
combination (within body-size priors) with the lowest max same-sex centroid similarity. -> work/pitch_search.json"""
import os, json, itertools, numpy as np, soundfile as sf, librosa, torch
from transformers import AutoFeatureExtractor, WavLMForXVector
DUB = os.path.expanduser("~/dubbing/models")
LJ = os.path.expanduser("~/.cache/ue_destruction/overlay/voice/Config/BRData/Human/voice_lines.json")
FINAL = "/mnt/c/Users/confido_employee/ue_scripts/voice/final"
fe = AutoFeatureExtractor.from_pretrained(f"{DUB}/wavlm-sv")
sv = WavLMForXVector.from_pretrained(f"{DUB}/wavlm-sv").cuda().eval()
lines = [l for l in json.load(open(LJ))["lines"] if l["verbal"]]
F = [0.90, 0.93, 0.96, 1.0, 1.04, 1.07, 1.10]
cent = {}
for l in lines:
    y, sr = sf.read(f"{FINAL}/{l['voice']}/{l['cat']}/{l['asset'].split('/')[-1].split('.')[0]}.wav", dtype="float32")
    y16 = librosa.resample(y, orig_sr=sr, target_sr=16000)
    for f in F:
        z = librosa.resample(y16, orig_sr=16000 * f, target_sr=16000) if f != 1.0 else y16   # played f x faster = pitch x f
        with torch.no_grad():
            e = torch.nn.functional.normalize(sv(**fe(z, sampling_rate=16000, return_tensors="pt").to("cuda")).embeddings[0], dim=-1).cpu().numpy()
        cent.setdefault((l["voice"], f), []).append(e)
C = {k: (lambda m: m / np.linalg.norm(m))(np.mean(v, axis=0)) for k, v in cent.items()}
# priors: body size / age (variants.json) -> allowed factors
prior = {"m01": [1.0, 1.04, 1.07], "m02": [0.90, 0.93, 0.96], "m03": [0.96, 1.0, 1.04], "m04": [0.93, 0.96, 1.0],
         "f01": [0.96, 1.0, 1.04], "f02": [0.90, 0.93, 0.96], "f03": [1.0, 1.04, 1.07]}
res = {}
for sex, vs in (("m", ["m01", "m02", "m03", "m04"]), ("f", ["f01", "f02", "f03"])):
    best = None
    for combo in itertools.product(*[prior[v] for v in vs]):
        sims = [float(np.dot(C[(a, fa)], C[(b, fb)])) for (a, fa), (b, fb) in itertools.combinations(zip(vs, combo), 2)]
        score = (max(sims), np.mean(sims))
        if best is None or score < best[0]: best = (score, combo)
    base = [float(np.dot(C[(a, 1.0)], C[(b, 1.0)])) for a, b in itertools.combinations(vs, 2)]
    res[sex] = dict(voices=vs, factors=best[1], max_sim=round(best[0][0], 3), mean_sim=round(best[0][1], 3), base_max=round(max(base), 3), base_mean=round(float(np.mean(base)), 3))
    print(sex, res[sex], flush=True)
json.dump(res, open(os.path.expanduser("~/.cache/ue_destruction/wave8/voice/work/pitch_search.json"), "w"), indent=1)
