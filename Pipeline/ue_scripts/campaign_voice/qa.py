"""W13 VOICE: QA + selection (GPU: faster-whisper large-v3, WavLM-SV). Run with spec.QA_VENV (wave-8 QA venv).
usage: qa.py centroids    WavLM centroid of each wave-8 voice (its verbal takes in ue_scripts/voice/final) -> WORK/centroids.json
       qa.py refs         pick one designed reference per character x style -> WORK/refs/chosen.json (+ trimmed reference WAVs)
       qa.py lines        Whisper + WavLM on every take of the plan -> WORK/lines_status.json, best take -> WORK/picked/<id>.wav
       qa.py human        Whisper + WavLM on the new human-category takes -> WORK/human_picks.json
Selection: Whisper text match (digits -> words, UK/US spelling normalised) >= 0.95 passes; among passing takes the highest WavLM
speaker similarity to the character's chosen reference(s) (human categories: to the wave-8 voice centroid) wins."""
import glob, json, os, shutil, sys
import numpy as np, soundfile as sf, librosa, torch   # torch first: faster-whisper finds cuBLAS through it
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import spec
from human_spec import HUMAN_CATS

W = spec.WORK
mode = sys.argv[1]
_wm = _fe = _sv = None


def models():
    global _wm, _fe, _sv
    if _wm is None:
        from faster_whisper import WhisperModel
        from transformers import AutoFeatureExtractor, WavLMForXVector
        _wm = WhisperModel(f"{spec.DUB}/faster-whisper-large-v3", device="cuda", compute_type="float16")
        _fe = AutoFeatureExtractor.from_pretrained(f"{spec.DUB}/wavlm-sv")
        _sv = WavLMForXVector.from_pretrained(f"{spec.DUB}/wavlm-sv").cuda().eval()
    return _wm, _fe, _sv


def load16(path, top_db=40):
    y, sr = sf.read(path, dtype="float32")
    if y.ndim > 1: y = y.mean(axis=1)
    yt = y
    if len(y) > 0:
        _, (i0, i1) = librosa.effects.trim(y, top_db=top_db, frame_length=512, hop_length=128)
        yt = y[max(0, i0 - int(0.04 * sr)): min(len(y), i1 + int(0.1 * sr))]
    return librosa.resample(yt, orig_sr=sr, target_sr=16000), len(yt) / sr, y, sr


def embed(y16):
    _, fe, sv = models()
    ye = y16 if len(y16) >= 8000 else np.pad(y16, (0, 8000 - len(y16)))
    with torch.no_grad():
        x = fe(ye, sampling_rate=16000, return_tensors="pt").to("cuda")
        e = torch.nn.functional.normalize(sv(**x).embeddings[0], dim=-1).cpu().numpy()
    return e


def transcribe(y16):
    wm, _, _ = models()
    segs, _ = wm.transcribe(y16, language="en", beam_size=5, condition_on_previous_text=False, without_timestamps=True)
    return " ".join(s.text for s in segs).strip()


def max_gap(y16):
    """Longest internal silence (s) between the first and last voiced frame (a TTS hiccup / pause inside a line)."""
    r = librosa.feature.rms(y=y16, frame_length=640, hop_length=320)[0]
    act = r > 0.03 * (r.max() + 1e-9)
    idx = np.where(act)[0]
    if len(idx) < 2: return 0.0
    gaps = np.diff(idx) - 1
    return float(gaps.max() * 0.02)


def nrm(v):
    return v / (np.linalg.norm(v) + 1e-9)


# ── centroids of the wave-8 voices ──────────────────────────────────────────────────────────────────────────────────────
def centroids():
    out = f"{W}/centroids.json"
    if os.path.exists(out):
        return {k: np.array(v) for k, v in json.load(open(out)).items()}
    vl = json.load(open(f"{spec.PROJ}/Config/BRData/Human/voice_lines.json"))["lines"]
    embs = {}
    for L in vl:
        if not L.get("verbal"): continue
        name = L["asset"].split("/")[-1].split(".")[0]
        f = f"{spec.W8_FINAL}/{L['voice']}/{L['cat']}/{name}.wav"
        if not os.path.exists(f): continue
        y16, _, _, _ = load16(f)
        embs.setdefault(L["voice"], []).append(embed(y16))
    cent = {v: nrm(np.mean(e, axis=0)).tolist() for v, e in embs.items()}
    os.makedirs(W, exist_ok=True)
    json.dump(cent, open(out, "w"))
    print("CENTROIDS", {v: len(e) for v, e in embs.items()}, flush=True)
    return {k: np.array(v) for k, v in cent.items()}


# ── references ───────────────────────────────────────────────────────────────────────────────────────────────────────
SEX = dict(reyes="f", varga="f", anchor="f", mendel="m", okafor="m", hollis="m", morrow="m", cardinal="m", isd="m", player="x")
BASE_FIRST = ["varga", "hollis", "morrow", "isd", "reyes", "okafor", "mendel", "anchor", "cardinal", "player"]


def f0_median(path):
    import parselmouth
    y, sr = sf.read(path, dtype="float64")
    p = parselmouth.Sound(y, sr).to_pitch_ac(time_step=0.01, pitch_floor=60, pitch_ceiling=700)
    f = p.selected_array["frequency"]; f = f[f > 0]
    return round(float(np.median(f)), 1) if len(f) else 0.0


URGENT_F0_MAX = dict(hollis=1.9)   # urgent / calm median F0: raised but not shrill (cornered Hollis may crack)


def ref_candidates():
    """Whisper + WavLM of every designed reference take (cached in WORK/refs/cand_cache.json)."""
    cf = f"{W}/refs/cand_cache.json"
    cache = json.load(open(cf)) if os.path.exists(cf) else {}
    out = {}
    for c, d in spec.CHARACTERS.items():
        for style in ("calm", "urgent"):
            if style not in d: continue
            folder = f"{W}/refs/{c}/{style}"
            meta = json.load(open(f"{folder}/meta.json"))
            for f in sorted(glob.glob(f"{folder}/[0-9]*.wav"), key=lambda p: int(os.path.basename(p)[:-4])):
                key = os.path.relpath(f, W)
                if key not in cache:
                    y16, dur, _, _ = load16(f)
                    heard = transcribe(y16)
                    cache[key] = dict(dur=round(dur, 2), heard=heard, match=round(spec.text_match(meta["text"], heard), 3),
                                      gap=round(max_gap(y16), 2), emb=[round(float(v), 5) for v in embed(y16)])
                if "f0" not in cache[key]:
                    cache[key]["f0"] = f0_median(f)
                x = dict(cache[key], wav=f, text=meta["text"], exp=round(len(meta["text"].split()) / 2.6 + 0.3, 2))
                x["emb"] = np.array(x["emb"])
                out.setdefault((c, style), []).append(x)
    json.dump(cache, open(cf, "w"))
    return out


def refs():
    """One reference per character x style. Discriminative: a voiceBase character's reference must be nearest to ITS wave-8 voice
    (margin over the other same-sex voices); every character's reference keeps its distance from the other characters' references
    (Reyes must not sound like Varga)."""
    cent = centroids()
    cands = ref_candidates()
    chosen = {}
    report = {}
    order = [(c, "calm") for c in BASE_FIRST] + [(c, "urgent") for c in BASE_FIRST if "urgent" in spec.CHARACTERS[c]]
    for c, style in order:
        d = spec.CHARACTERS[c]; base = d.get("base"); sex = SEX[c]
        cs = cands[(c, style)]
        typical = nrm(np.mean([x["emb"] for x in cs], axis=0))
        others = [np.array(chosen[o]["calm"]["emb"]) for o in chosen if o != c and SEX[o] == sex and sex != "x"]
        other_cent = [v for k, v in cent.items() if k != base and k[0] == sex] if base else []
        for x in cs:
            e = x["emb"]
            x["ok"] = x["match"] >= 0.9 and x["gap"] <= 1.0 and 0.5 * x["exp"] <= x["dur"] <= 2.0 * x["exp"]
            x["base_sim"] = round(float(np.dot(e, cent[base])), 3) if base else None
            x["margin"] = round(x["base_sim"] - max(float(np.dot(e, v)) for v in other_cent), 3) if base else None
            x["other_max"] = round(max([float(np.dot(e, o)) for o in others] or [0.0]), 3)
            s = 0.3 * x["match"] - 0.8 * x["other_max"]
            s += (x["base_sim"] + 3.0 * x["margin"]) if base else float(np.dot(e, typical))
            if style == "urgent":
                s += 1.5 * float(np.dot(e, np.array(chosen[c]["calm"]["emb"])))
                ratio = x["f0"] / max(1.0, chosen[c]["calm"]["f0"])
                x["f0_ratio"] = round(ratio, 2)
                s -= 2.0 * max(0.0, ratio - URGENT_F0_MAX.get(c, 1.35)) + 1.0 * max(0.0, 1.1 - ratio)
            x["score"] = round(s, 4)
        pool = [x for x in cs if x["ok"]] or sorted(cs, key=lambda x: -x["match"])[:3]
        best = max(pool, key=lambda x: x["score"])
        y, sr = sf.read(best["wav"], dtype="float32")
        _, (i0, i1) = librosa.effects.trim(y, top_db=40, frame_length=512, hop_length=128)
        ref = f"{W}/refs/{c}/{style}_chosen.wav"
        sf.write(ref, y[max(0, i0 - int(0.05 * sr)): min(len(y), i1 + int(0.15 * sr))], sr)
        chosen.setdefault(c, {})[style] = dict(wav=ref, src=best["wav"], text=best["text"], match=best["match"], heard=best["heard"],
                                               base_sim=best["base_sim"], margin=best["margin"], other_max=best["other_max"], f0=best["f0"],
                                               emb=[round(float(v), 5) for v in best["emb"]])
        report[f"{c}/{style}"] = [dict({k: v for k, v in x.items() if k != "emb"}, chosen=x is best) for x in cs]
        print(f"REF {c}/{style}: pick {os.path.basename(best['wav'])} match {best['match']} base_sim {best['base_sim']} margin {best['margin']} "
              f"other_max {best['other_max']} f0 {best['f0']} (margins {[x['margin'] for x in cs] if base else '-'}, ok {sum(x['ok'] for x in cs)}/{len(cs)})", flush=True)
    json.dump(chosen, open(f"{W}/refs/chosen.json", "w"), indent=1)
    json.dump(report, open(f"{W}/refs/qa.json", "w"), indent=1)
    names = [c for c in BASE_FIRST]
    E = {c: np.array(chosen[c]["calm"]["emb"]) for c in names}
    print("REF calm similarity matrix:", names)
    for a in names:
        print("  ", a.ljust(9), " ".join(f"{float(np.dot(E[a], E[b])):.2f}" for b in names), flush=True)
    for c in names:
        sims = sorted(((float(np.dot(E[c], v)), k) for k, v in cent.items()), reverse=True)[:2]
        print(f"   {c}: nearest wave-8 voice {sims[0][1]} {sims[0][0]:.3f}, next {sims[1][1]} {sims[1][0]:.3f}", flush=True)


# ── lines ────────────────────────────────────────────────────────────────────────────────────────────────────────────
def lines():
    plan = json.load(open(f"{W}/plan.json"))
    chosen = json.load(open(f"{W}/refs/chosen.json"))
    cache_f = f"{W}/qa_takes.json"
    cache = json.load(open(cache_f)) if os.path.exists(cache_f) else {}
    status_f = f"{W}/lines_status.json"
    status = json.load(open(status_f)) if os.path.exists(status_f) else {}
    os.makedirs(f"{W}/picked", exist_ok=True)
    n_new = 0
    for lid, P in plan.items():
        d = f"{W}/takes/{lid}"
        if not os.path.isdir(d): continue
        if os.path.exists(f"{d}/hash.txt") and open(f"{d}/hash.txt").read().strip() != P["hash"]: continue
        takes = sorted(glob.glob(f"{d}/[0-9]*.wav"), key=lambda p: int(os.path.basename(p)[:-4]))
        ref_style = np.array(chosen[P["speaker"]][P["style"]]["emb"]); ref_calm = np.array(chosen[P["speaker"]]["calm"]["emb"])
        exp = len(P["tts_text"].split()) / 2.6 + 0.3
        res = []
        if not takes: continue
        for f in takes:
            key = f"{lid}/{os.path.basename(f)}/{P['hash']}"
            if key not in cache:
                y16, dur, _, _ = load16(f)
                heard = transcribe(y16)
                e = embed(y16)
                cache[key] = dict(dur=round(dur, 3), heard=heard, match=round(spec.text_match(P["text"], heard), 3),
                                  spk=round(0.6 * float(np.dot(e, ref_style)) + 0.4 * float(np.dot(e, ref_calm)), 4), gap=round(max_gap(y16), 2))
                n_new += 1
            r = dict(cache[key], take=os.path.basename(f))
            r["match"] = round(spec.text_match(P["text"], r["heard"]), 3)   # recomputed: the metric may change, the transcript is cached
            r["ok"] = r["match"] >= 0.95 and r["gap"] <= 1.2 and 0.35 * exp <= r["dur"] <= 2.4 * exp + 0.5
            res.append(r)
        passing = [r for r in res if r["ok"]]
        best = max(passing, key=lambda r: r["spk"]) if passing else max(res, key=lambda r: (round(r["match"], 2), r["spk"]))
        shutil.copy(f"{d}/{best['take']}", f"{W}/picked/{lid}.wav")
        status[lid] = dict(hash=P["hash"], n=len(takes), pass_=bool(passing), best=best["take"], match=best["match"], spk=best["spk"],
                           heard=best["heard"], dur=best["dur"], npass=len(passing))
        status[lid]["pass"] = status[lid].pop("pass_")
        if n_new % 40 == 0:
            json.dump(cache, open(cache_f, "w")); json.dump(status, open(status_f, "w"), indent=1)
    json.dump(cache, open(cache_f, "w")); json.dump(status, open(status_f, "w"), indent=1)
    sel = [status[l] for l in plan if l in status]
    print(f"QA LINES: {n_new} takes checked; {sum(s['pass'] for s in sel)}/{len(plan)} lines pass, "
          f"{len(plan) - len(sel)} without takes; fails: {[l for l in plan if l in status and not status[l]['pass']]}", flush=True)


# ── human categories ─────────────────────────────────────────────────────────────────────────────────────────────────
def human():
    cent = centroids()
    cache_f = f"{W}/human_qa.json"
    cache = json.load(open(cache_f)) if os.path.exists(cache_f) else {}
    picks = {}
    for f in sorted(glob.glob(f"{W}/human/*/*/*.wav")):
        key = os.path.relpath(f, f"{W}/human")
        if key in cache: continue
        v, c, name = key.split("/")
        i = int(name.split("_")[0])
        text = HUMAN_CATS[c]["lines"][i][0]
        y16, dur, _, _ = load16(f)
        heard = transcribe(y16)
        e = embed(y16)
        cache[key] = dict(dur=round(dur, 3), heard=heard, match=round(spec.text_match(text, heard), 3), spk=round(float(np.dot(e, cent[v])), 4),
                          gap=round(max_gap(y16), 2))
    json.dump(cache, open(cache_f, "w"), indent=1)
    rows = {}
    for key, r in cache.items():
        v, c, name = key.split("/")
        i = int(name.split("_")[0])
        r = dict(r, key=key)
        r["match"] = round(spec.text_match(HUMAN_CATS[c]["lines"][i][0], r["heard"]), 3)
        rows.setdefault((v, c, i), []).append(r)
    npass = 0
    for (v, c, i), rs in sorted(rows.items()):
        cs = HUMAN_CATS[c]
        for r in rs:
            r["ok"] = r["match"] >= 0.95 and r["dur"] <= cs["maxs"] * 1.3 and r["gap"] <= 0.8
        ok = [r for r in rs if r["ok"]]
        npass += bool(ok)
        best = max(ok, key=lambda r: r["spk"]) if ok else max(rs, key=lambda r: (round(r["match"], 2), r["spk"]))
        picks.setdefault(v, {}).setdefault(c, {})[str(i)] = dict(best, passed=bool(ok), text=cs["lines"][i][0])
    json.dump(picks, open(f"{W}/human_picks.json", "w"), indent=1)
    print(f"QA HUMAN: {npass}/{len(rows)} lines pass", flush=True)


if __name__ == "__main__":
    {"centroids": centroids, "refs": refs, "lines": lines, "human": human}[mode]()
