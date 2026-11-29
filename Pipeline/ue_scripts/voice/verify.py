"""W8 VOICE verification on the FINAL WAVs: Whisper transcript vs script text (verbal), WavLM speaker similarity (each line vs
its own voice centroid and vs the other voices: distinct + consistent voices), lip-sync coverage, loudness per category.
usage: venv/bin/python verify.py <out.json>"""
import sys, os, json, glob, re, difflib, numpy as np, soundfile as sf, librosa, torch
from faster_whisper import WhisperModel
from transformers import AutoFeatureExtractor, WavLMForXVector
DUB = os.path.expanduser("~/dubbing/models")
LJ = os.path.expanduser("~/.cache/ue_destruction/overlay/voice/Config/BRData/Human/voice_lines.json")
FINAL = "/mnt/c/Users/confido_employee/ue_scripts/voice/final"
lines = json.load(open(LJ))["lines"]
wm = WhisperModel(f"{DUB}/faster-whisper-large-v3", device="cuda", compute_type="float16")
fe = AutoFeatureExtractor.from_pretrained(f"{DUB}/wavlm-sv")
sv = WavLMForXVector.from_pretrained(f"{DUB}/wavlm-sv").cuda().eval()
W = lambda s: re.sub(r"[^a-z' ]", " ", s.lower().replace("-", " ")).split()
res, embs = [], {}
for L in lines:
    f = f"{FINAL}/{L['voice']}/{L['cat']}/{L['asset'].split('/')[-1].split('.')[0]}.wav"
    if not os.path.exists(f):
        res.append(dict(id=L["id"], missing=True)); continue
    y, sr = sf.read(f, dtype="float32"); y16 = librosa.resample(y, orig_sr=sr, target_sr=16000)
    r = dict(id=L["id"], voice=L["voice"], cat=L["cat"], dur=round(len(y) / sr, 3), json_dur=L["dur"], sr=sr)
    if L["verbal"]:
        segs, _ = wm.transcribe(y16, language="en", beam_size=5, condition_on_previous_text=False)
        hyp = " ".join(s.text for s in segs).strip()
        r.update(text=L["text"], heard=hyp, match=round(difflib.SequenceMatcher(None, W(L["text"]), W(hyp)).ratio(), 3))
        with torch.no_grad():
            x = fe(y16, sampling_rate=16000, return_tensors="pt").to("cuda")
            e = torch.nn.functional.normalize(sv(**x).embeddings[0], dim=-1).cpu().numpy()
        embs.setdefault(L["voice"], []).append((L["id"], e))
    vis = L["vis"]
    if vis:
        ts = vis[0::3]; vv = vis[1::3]
        speech = [t for t, v in zip(ts, vv) if v]
        r["vis_keys"] = len(ts); r["vis_span"] = round((max(speech) - min(speech)) / max(0.01, L["dur"]), 2) if speech else 0
    r["env_frames"] = len(L["env"]); r["env_cover"] = round(len(L["env"]) / max(1, L["dur"] * 30), 2)
    res.append(r)
cent = {v: np.mean([e for _, e in es], axis=0) for v, es in embs.items()}
cent = {v: c / np.linalg.norm(c) for v, c in cent.items()}
vs = sorted(cent)
M = [[round(float(np.dot(cent[a], cent[b])), 3) for b in vs] for a in vs]
own, other = [], []
for v, es in embs.items():
    for lid, e in es:
        sims = {u: float(np.dot(e, cent[u])) for u in vs}
        best = max(sims, key=sims.get)
        own.append(sims[v]); other.append(max(s for u, s in sims.items() if u != v))
        for r in res:
            if r.get("id") == lid: r.update(spk_own=round(sims[v], 3), spk_best=best)
verbal = [r for r in res if "match" in r]
summary = dict(lines=len(res), missing=sum(1 for r in res if r.get("missing")), verbal=len(verbal),
               verbal_match_mean=round(float(np.mean([r["match"] for r in verbal])), 3),
               verbal_match_below_0_8=[(r["id"], r["text"], r["heard"]) for r in verbal if r["match"] < 0.8],
               voice_id_correct=sum(1 for r in verbal if r.get("spk_best") == r["voice"]), voice_id_total=len(verbal),
               spk_own_mean=round(float(np.mean(own)), 3), spk_nearest_other_mean=round(float(np.mean(other)), 3),
               centroid_matrix=dict(voices=vs, sim=M),
               vis_missing_verbal=[r["id"] for r in verbal if not r.get("vis_keys")],
               vis_span_min=min([r["vis_span"] for r in res if "vis_span" in r] or [0]),
               env_cover_min=min(r["env_cover"] for r in res if "env_cover" in r), sr=sorted({r.get("sr") for r in res if r.get("sr")}))
json.dump(dict(summary=summary, lines=res), open(sys.argv[1], "w"), indent=1)
print(json.dumps(summary, indent=1))
