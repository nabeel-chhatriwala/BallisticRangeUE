"""W8 VOICE: pick takes, process, derive, lip-sync data -> final WAVs + Config/BRData/Human/voice_lines.json.

usage: ~/.cache/ue_destruction/wave8/voice/venv/bin/python build_lines.py [voices=m01,...] [stage=qa|build|all]
  qa    : Whisper (large-v3, word timestamps) + WavLM speaker embedding + pitch/voicing per candidate -> work/qa/<voice>.json
  build : selection (per-category filters), trim, high-pass, loudness per category, 48 kHz 16-bit mono, breath_wet derivation
          (wet rattle layer), visemes (Whisper words -> g2p_en ARPAbet -> 15 visemes) + 30 Hz RMS envelope.
Outputs: C:/Users/confido_employee/ue_scripts/voice/final/<voice>/<cat>/SW_<voice>_<cat>_<nn>.wav, work/report.json, lines json.
"""
import difflib, glob, json, os, re, sys, zlib
import numpy as np, soundfile as sf, librosa, torch
import scipy.signal as sps
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from voice_spec import VOICES, CATS, DERIVED, JAW, LUFS

WORK = os.path.expanduser("~/.cache/ue_destruction/wave8/voice/work")
CAND = f"{WORK}/cand"
QA = f"{WORK}/qa"
FINAL = "/mnt/c/Users/confido_employee/ue_scripts/voice/final"
LINES_JSON = os.path.expanduser("~/.cache/ue_destruction/overlay/voice/Config/BRData/Human/voice_lines.json")
SR_OUT = 48000
args = dict(a.split("=", 1) for a in sys.argv[1:])
voices = args.get("voices", ",".join(VOICES)).split(",")
stage = args.get("stage", "all")
os.makedirs(QA, exist_ok=True)

INTERJ = re.compile(r"^(a+h*|a+g+h*|a+r+g+h*|u+g+h*|u+h+|h+u+h+|h+a+h*|h+|hh+|o+h+|o+w+|n+g+h*|n+n+h*|h*n+g+h+|m+|m+h+|h+m+|e+h+|g+a+h+|k+h+|h+k+|ha|huh|uh|oh|ah|ugh|agh|argh|ow|hm+|nh+|ng+h+|whoa|ooh|aah|ach|ack|gah|hah|heh|hnn+gh|hnngh|hngh|nnngh|nngh|ahh+|aa+h|uhh+|ohh+|uff|oof|ugh+)$")


def words(s):
    return re.sub(r"[^a-z' ]", " ", s.lower().replace("-", " ")).split()


def is_interj(w):
    w = w.strip("'")
    return bool(INTERJ.match(w)) or w == ""


def laughy(r):
    """'ha ha' / 'heh heh' heard with voicing: could read as laughter (never acceptable here)."""
    toks = [w for w in words(r["hyp"]) if re.match(r"^(ha+h?|he+h?|hah|heh|hee)$", w)]
    return len(toks) >= 2 and r["voiced"] > 0.25


_cmu = None


def cmu():
    global _cmu
    if _cmu is None:
        from nltk.corpus import cmudict
        _cmu = set(cmudict.dict().keys())
    return _cmu


def textsim(a, b):
    return difflib.SequenceMatcher(None, words(a), words(b)).ratio()


def trim(y, sr, top_db):
    if len(y) == 0:
        return y
    _, (i0, i1) = librosa.effects.trim(y, top_db=top_db, frame_length=512, hop_length=128)
    pad0, pad1 = int(0.04 * sr), int(0.10 * sr)
    return y[max(0, i0 - pad0): min(len(y), i1 + pad1)]


# ───────────────────────────────────────────── stage qa ─────────────────────────────────────────────
def stage_qa():
    from faster_whisper import WhisperModel
    from transformers import AutoFeatureExtractor, WavLMForXVector
    global parselmouth
    import parselmouth
    DUB = os.path.expanduser("~/dubbing/models")
    wm = WhisperModel(f"{DUB}/faster-whisper-large-v3", device="cuda", compute_type="float16")
    fe = AutoFeatureExtractor.from_pretrained(f"{DUB}/wavlm-sv")
    sv = WavLMForXVector.from_pretrained(f"{DUB}/wavlm-sv").cuda().eval()
    for v in voices:
        out = f"{QA}/{v}.json"
        res = json.load(open(out)) if os.path.exists(out) else {}
        n0 = len(res)
        for f in sorted(glob.glob(f"{CAND}/{v}/*/*.wav")):
            key = os.path.relpath(f, CAND)
            if key in res:
                continue
            cat = key.split("/")[1]
            y, sr = sf.read(f, dtype="float32")
            yt = trim(y, sr, 40)
            y16 = librosa.resample(yt, orig_sr=sr, target_sr=16000)
            segs, _ = wm.transcribe(y16, language="en", beam_size=5 if CATS[cat]["verbal"] else 1, word_timestamps=False,
                                    condition_on_previous_text=False, without_timestamps=True)
            hyp = " ".join(s.text for s in segs).strip()
            # pitch / voicing on the active part
            # Praat autocorrelation pitch (Boersma 1993), 20 ms steps; unvoiced frames = 0
            pt = parselmouth.Sound(y16.astype(np.float64), 16000).to_pitch_ac(time_step=0.02, pitch_floor=70, pitch_ceiling=1100)
            f0 = pt.selected_array["frequency"]
            rms = librosa.feature.rms(y=y16, frame_length=1024, hop_length=320, center=True)[0]
            n = min(len(rms), len(f0))
            f0 = f0[:n]; vf = f0 > 0
            act = rms[:n] > 0.12 * (rms.max() + 1e-9)
            voiced = float(np.mean(vf[act])) if act.any() else 0.0
            f0v = f0[vf]
            # syllable / burst rate (laughter ~4-6 /s; panting ~1-3 /s)
            env = sps.savgol_filter(rms, 5, 2) if len(rms) > 5 else rms
            pk, _ = sps.find_peaks(env, height=0.3 * env.max(), distance=4, prominence=0.15 * env.max())
            with torch.no_grad():
                ye = y16 if len(y16) >= 8000 else np.pad(y16, (0, 8000 - len(y16)))   # WavLM x-vector TDNN needs >= ~0.3 s
                x = fe(ye, sampling_rate=16000, return_tensors="pt").to("cuda")
                e = torch.nn.functional.normalize(sv(**x).embeddings[0], dim=-1).cpu().numpy()
            res[key] = dict(cat=cat, dur=round(len(yt) / sr, 3), raw_dur=round(len(y) / sr, 3), hyp=hyp, voiced=round(voiced, 3),
                            f0med=float(np.median(f0v)) if len(f0v) else 0.0, f0p90=float(np.percentile(f0v, 90)) if len(f0v) else 0.0,
                            peaks=int(len(pk)), rate=round(len(pk) / max(0.3, len(yt) / sr), 2), active=round(float(act.mean()) if n else 0, 3),
                            peak_db=round(float(20 * np.log10(np.abs(yt).max() + 1e-9)), 1), emb=[round(float(a), 5) for a in e])
            if len(res) % 25 == 0:
                json.dump(res, open(out, "w"))
                print(f"qa {v}: {len(res)}", flush=True)
        json.dump(res, open(out, "w"))
        print(f"QA {v}: {len(res) - n0} new, {len(res)} total", flush=True)


# ───────────────────────────────────────────── selection ─────────────────────────────────────────────
def select(v, qa):
    sex = VOICES[v]["sex"]
    # speaker centroid from text-correct verbal takes (voice consistency across lines: VoiceDesign re-creates the voice per call)
    embs = []
    for key, r in qa.items():
        c, li = r["cat"], int(os.path.basename(key).split("_")[0])
        if CATS[c]["verbal"] and textsim(CATS[c]["lines"][li][0], r["hyp"]) >= 0.8:
            embs.append(np.array(r["emb"]))
    cent = np.mean(embs, axis=0); cent /= np.linalg.norm(cent)
    picks, rejected = {}, {}
    for c, spec in CATS.items():
        kind, maxs = spec["kind"], spec["maxs"]
        for li, (text, _) in enumerate(spec["lines"]):
            cands = []
            for key, r in qa.items():
                if r["cat"] != c or int(os.path.basename(key).split("_")[0]) != li:
                    continue
                r = dict(r, key=key)
                r["spk"] = float(np.dot(np.array(r["emb"]), cent))
                r["txt"] = textsim(text, r["hyp"])
                hw = words(r["hyp"])
                tw = set(words(text))
                foreign = [w for w in hw if not is_interj(w) and w not in tw]
                d, why = r["dur"], []
                if d > maxs * 1.3 and kind not in ("breath", "gasp"): why.append(f"long {d:.2f}")
                if r["peak_db"] < -30: why.append("silent")
                if kind == "speech":
                    if r["txt"] < 0.75: why.append(f"text {r['txt']:.2f}")
                    score = r["spk"] * 2 + r["txt"] - 0.2 * max(0, d - maxs)
                elif kind == "speech_soft":
                    if r["txt"] < 0.5: why.append(f"text {r['txt']:.2f}")
                    score = r["spk"] * 2 + r["txt"] - r["f0med"] / 800.0   # whimpers: prefer the softer (lower) takes
                elif kind == "grunt":
                    if not 0.15 <= d <= 1.15: why.append(f"dur {d:.2f}")
                    if len(hw) > 2 or foreign: why.append(f"words {r['hyp']!r}")
                    score = r["spk"] - abs(d - 0.45)
                elif kind == "cry":
                    if not 0.45 <= d <= 3.0: why.append(f"dur {d:.2f}")
                    if foreign: why.append(f"words {r['hyp']!r}")
                    if r["voiced"] < 0.35: why.append(f"unvoiced {r['voiced']:.2f}")
                    score = r["spk"] + 0.5 * r["voiced"] - 0.3 * abs(d - 1.4)
                elif kind == "scream":
                    lo = 230 if sex == "m" else 330
                    if not 0.9 <= d <= 3.8: why.append(f"dur {d:.2f}")
                    if r["voiced"] < 0.55: why.append(f"unvoiced {r['voiced']:.2f}")
                    if r["f0med"] < lo: why.append(f"low F0 {r['f0med']:.0f}")
                    if r["active"] < 0.55: why.append(f"gappy {r['active']:.2f}")
                    if foreign: why.append(f"words {r['hyp']!r}")
                    score = r["spk"] + r["active"] + 0.3 * r["voiced"] - 0.2 * abs(d - 2.2)
                elif kind == "breath":
                    if not 1.4 <= d <= 6.8: why.append(f"dur {d:.2f}")
                    # TTS pants are often half-voiced ('ha... ha...'): such takes are DEVOICED in processing (HPSS: the pitched
                    # part is removed, the breath noise with this voice's vocal-tract colouring stays), so no 'ha ha' reaches the
                    # game. Laughter is ~4-5 syllables/s (Bachorowski et al. 2001), panting ~1-2.5 breaths/s: the rate gate stays.
                    if r["rate"] > 2.6: why.append(f"rate {r['rate']:.1f}/s (laugh-like)")
                    if foreign and r["voiced"] > 0.25 and not all(re.match(r"^(ha+h?|huh+|hah|uh+|ah+|hhh*|phew)$", w) for w in foreign):
                        why.append(f"words {r['hyp']!r}")
                    r["devoice"] = r["voiced"] > (0.45 if c == "breath_labored" else 0.15)
                    score = r["spk"] - 0.5 * r["voiced"] - 0.15 * abs(d - 3.8)
                elif kind == "cough":
                    if not 0.4 <= d <= 3.0: why.append(f"dur {d:.2f}")
                    if foreign and r["voiced"] > 0.3: why.append(f"words {r['hyp']!r}")
                    if r["peaks"] < 1: why.append("no burst")
                    if r["voiced"] > 0.6: why.append(f"voiced {r['voiced']:.2f}")
                    if laughy(r): why.append(f"laugh-like {r['hyp']!r}")
                    score = r["spk"] - 0.2 * abs(d - 1.4)
                elif kind == "moan":
                    if not 0.6 <= d <= 3.9: why.append(f"dur {d:.2f}")
                    if foreign: why.append(f"words {r['hyp']!r}")
                    if r["voiced"] < 0.25: why.append(f"unvoiced {r['voiced']:.2f}")
                    hi = 260 if sex == "m" else 420
                    if r["f0med"] > hi: why.append(f"high F0 {r['f0med']:.0f}")
                    score = r["spk"] - 0.2 * abs(d - 2.0)
                elif kind == "gasp":
                    if not 0.3 <= d <= 3.6: why.append(f"dur {d:.2f}")
                    if foreign and r["voiced"] > 0.3: why.append(f"words {r['hyp']!r}")
                    if r["voiced"] > 0.7: why.append(f"voiced {r['voiced']:.2f}")
                    score = r["spk"] - 0.3 * abs(d - 1.1)
                r["score"] = score
                r["why"] = why
                cands.append(r)
            ok = sorted([r for r in cands if not r["why"]], key=lambda r: -r["score"])
            picks[(c, li)] = ok[: spec["keep"]]
            rejected[(c, li)] = [(os.path.basename(r["key"]), r["why"]) for r in cands if r["why"]]
    return picks, rejected, cent


# ───────────────────────────────────────────── processing ─────────────────────────────────────────────
def lufs(y, sr):
    import pyloudnorm as pyln
    m = pyln.Meter(sr, block_size=min(0.4, max(0.1, len(y) / sr * 0.5)))
    try:
        return m.integrated_loudness(y)
    except Exception:
        return 20 * np.log10(np.sqrt(np.mean(y ** 2)) + 1e-9) - 0.7


def devoice(y, sr, keep, seed=0):
    """Whisperise a half-voiced breath take (DAFX 'whisperization', Zoelzer ed. 2011 ch. 7): per 1024-pt frame the cepstrally
    smoothed spectral envelope (lifter 2 ms: removes the harmonic fine structure of any F0 < 500 Hz, keeps this voice's
    vocal-tract formants) excites Gaussian noise; frame energy follows the original. 'keep' x the original stays (a trace
    of voicing, natural in effortful breathing). Result: the breath rhythm and colour of the take without a pitched 'ha'."""
    rng = np.random.default_rng(seed)
    n_fft, hop = 1024, 128
    D = librosa.stft(y, n_fft=n_fft, hop_length=hop)
    logm = np.log(np.abs(D) + 1e-7)
    cep = np.fft.irfft(logm, n=n_fft, axis=0)
    L = int(0.002 * sr)
    cep[L:n_fft - L + 1] = 0.0
    env = np.exp(np.fft.rfft(cep, n=n_fft, axis=0).real)
    N = (rng.standard_normal(D.shape) + 1j * rng.standard_normal(D.shape)) / np.sqrt(2)
    w = librosa.istft(env * N, hop_length=hop, length=len(y))
    # frame energy match (20 ms)
    fl = int(0.02 * sr)
    def frms(z):
        return np.sqrt(np.convolve(z ** 2, np.ones(fl) / fl, mode="same") + 1e-12)
    w = w * (frms(y) / frms(w))
    return (w * (1.0 - keep) + keep * y).astype(np.float32)


def process(y, sr, cat, top_db):
    y = trim(y, sr, top_db)
    y = y - np.mean(y)
    b, a = sps.butter(2, 70 / (sr / 2), "high")
    y = sps.filtfilt(b, a, y).astype(np.float32)
    y = librosa.resample(y, orig_sr=sr, target_sr=SR_OUT, res_type="soxr_hq").astype(np.float32)
    n_in, n_out = int(0.004 * SR_OUT), int(0.03 * SR_OUT)
    y[:n_in] *= np.linspace(0, 1, n_in)
    y[-n_out:] *= np.linspace(1, 0, n_out)
    L = lufs(y, SR_OUT)
    g = 10 ** ((LUFS[cat] - L) / 20) if np.isfinite(L) else 1.0
    y = y * g
    pk = np.abs(y).max()
    if pk > 0.89:  # -1 dBFS ceiling: soft knee from -5.4 dBFS (unity below the knee, tanh above, continuous slope)
        C, K = 0.89, 0.534
        a = np.abs(y)
        y = np.where(a > K, np.sign(y) * (K + (C - K) * np.tanh((a - K) / (C - K))), y)
    return y.astype(np.float32), L


def wet_layer(y, sr, seed):
    """Wet rattle / gurgle for lung wounds (blood + air in the airway): bubbles after van den Doel 2005, 'Physically based
    models for liquid sounds' (ACM TAP 2:534-546): f(t) = f0 (1 + xi*d*t), decay d = 0.13 f0 + 0.0072 f0^1.5, amplitude ~ r^1.5;
    f0 = 3.26 / r (Minnaert, r in m). Event rate follows the breath's airflow envelope. Plus a flutter of secretions
    (band-passed noise, 15-30 Hz amplitude modulation)."""
    rng = np.random.default_rng(seed)
    n = len(y)
    env = librosa.feature.rms(y=y, frame_length=2048, hop_length=480, center=True)[0]
    env = env / (env.max() + 1e-9)
    t_env = np.arange(len(env)) * 480 / sr
    e = np.interp(np.arange(n) / sr, t_env, env)
    out = np.zeros(n, np.float32)
    rate = 55.0 * e ** 1.5
    t = 0.0
    while t < n / sr:
        lam = max(1.0, 55.0)
        t += rng.exponential(1 / lam)
        i = int(t * sr)
        if i >= n: break
        if rng.random() > rate[i] / lam: continue
        r = np.exp(rng.uniform(np.log(0.003), np.log(0.012)))  # bubble radius 3-12 mm -> f0 270-1090 Hz
        f0 = 3.26 / r
        d = 0.13 * f0 + 0.0072 * f0 ** 1.5
        L = int(min(0.08, 6 / d) * sr)
        tt = np.arange(L) / sr
        xi = 0.1
        ph = 2 * np.pi * f0 * (tt + 0.5 * xi * d * tt ** 2)
        a = (r / 0.012) ** 1.5 * rng.uniform(0.5, 1.0)
        s = a * np.sin(ph) * np.exp(-d * tt)
        j = min(n, i + L)
        out[i:j] += s[: j - i] * e[i]
    # secretions flutter
    nz = rng.standard_normal(n).astype(np.float32)
    b, a = sps.butter(2, [150 / (sr / 2), 700 / (sr / 2)], "band")
    nz = sps.lfilter(b, a, nz)
    am = 0.5 + 0.5 * np.sin(2 * np.pi * np.cumsum(rng.uniform(15, 30, n)) / sr)
    flutter = nz * am * e
    rms_y = np.sqrt(np.mean(y ** 2)) + 1e-9
    out *= rms_y / (np.sqrt(np.mean(out ** 2)) + 1e-9) * 10 ** (-7 / 20)
    flutter *= rms_y / (np.sqrt(np.mean(flutter ** 2)) + 1e-9) * 10 ** (-13 / 20)
    return (y + out + flutter).astype(np.float32)


# ───────────────────────────────────────────── visemes ─────────────────────────────────────────────
# 15-viseme set (Oculus / MPEG-4 style): 0 sil, 1 PP, 2 FF, 3 TH, 4 DD, 5 kk, 6 CH, 7 SS, 8 nn, 9 RR, 10 aa, 11 E, 12 ih, 13 oh, 14 ou
ARPA = {"P": [1], "B": [1], "M": [1], "F": [2], "V": [2], "TH": [3], "DH": [3], "T": [4], "D": [4], "K": [5], "G": [5], "NG": [5],
        "CH": [6], "JH": [6], "SH": [6], "ZH": [6], "S": [7], "Z": [7], "N": [8], "L": [8], "R": [9], "ER": [9],
        "AA": [10], "AH": [10], "AE": [11], "EH": [11], "IH": [12], "IY": [12], "Y": [12], "AO": [13], "OW": [13, 14],
        "UH": [14], "UW": [14], "W": [14], "AY": [10, 12], "AW": [10, 14], "OY": [13, 12], "EY": [11, 12], "HH": [10]}
VOWELS = {"AA", "AH", "AE", "EH", "IH", "IY", "AO", "OW", "UH", "UW", "AY", "AW", "OY", "EY", "ER"}
_g2p = None


def g2p(word):
    global _g2p
    if _g2p is None:
        from g2p_en import G2p
        _g2p = G2p()
    return [re.sub(r"\d", "", p) for p in _g2p(word) if re.sub(r"\d", "", p) in ARPA]


def ph_weight(p):
    if p in ("AY", "AW", "OY", "EY", "OW"): return 2.0
    if p in VOWELS: return 1.6
    if p in ("P", "B", "T", "D", "K", "G"): return 0.7
    if p == "HH": return 0.6
    return 1.0


_ctc = None


def ctc_align(y16, words):
    """Forced alignment of the heard words on the final audio: wav2vec2-base-960h CTC (Baevski et al. 2020) + Viterbi over
    the blank-extended character sequence (Graves et al. 2006). Whisper's own word timestamps drift by up to ~0.5 s around
    pauses in these short emotional takes; CTC frames are 20 ms. Returns [(word, t0, t1)]."""
    global _ctc
    from transformers import Wav2Vec2ForCTC, Wav2Vec2Processor
    if _ctc is None:
        _ctc = (Wav2Vec2Processor.from_pretrained("facebook/wav2vec2-base-960h"), Wav2Vec2ForCTC.from_pretrained("facebook/wav2vec2-base-960h").eval())
    proc, model = _ctc
    vocab = proc.tokenizer.get_vocab()
    words = [w for w in (re.sub(r"[^A-Z']", "", w.upper()) for w in words) if w]
    if not words:
        return []
    toks, owner = [], []
    for wi, w in enumerate(words):
        if wi: toks.append(vocab["|"]); owner.append(-1)
        for ch in w:
            toks.append(vocab[ch]); owner.append(wi)
    x = proc(y16, sampling_rate=16000, return_tensors="pt").input_values
    with torch.no_grad():
        em = torch.log_softmax(model(x).logits[0], dim=-1).numpy()
    T, blank = em.shape[0], 0
    ext = [blank]
    for t_ in toks: ext += [t_, blank]
    S = len(ext)
    NEG = -1e30
    dp = np.full((T, S), NEG); bp = np.zeros((T, S), np.int32)
    dp[0, 0] = em[0, blank]
    if S > 1: dp[0, 1] = em[0, ext[1]]
    for t in range(1, T):
        for s_ in range(S):
            best, arg = dp[t - 1, s_], s_
            if s_ >= 1 and dp[t - 1, s_ - 1] > best: best, arg = dp[t - 1, s_ - 1], s_ - 1
            if s_ >= 2 and ext[s_] != blank and ext[s_] != ext[s_ - 2] and dp[t - 1, s_ - 2] > best: best, arg = dp[t - 1, s_ - 2], s_ - 2
            dp[t, s_] = best + em[t, ext[s_]]; bp[t, s_] = arg
    s_ = S - 1 if S < 2 or dp[T - 1, S - 1] >= dp[T - 1, S - 2] else S - 2
    path = [0] * T
    for t in range(T - 1, -1, -1):
        path[t] = s_; s_ = bp[t, s_]
    fr = 320 / 16000.0
    span = {}
    for t, st in enumerate(path):
        if st % 2 == 1:
            wi = owner[(st - 1) // 2]
            if wi >= 0:
                a0, a1 = span.get(wi, (t, t)); span[wi] = (min(a0, t), max(a1, t))
    return [(words[wi], span[wi][0] * fr, (span[wi][1] + 1) * fr) for wi in sorted(span)]


def visemes_for_words(wlist, dur):
    """wlist: [(word, t0, t1)] -> flat [t, viseme, weight, ...] (keys at phoneme starts, sil in gaps and at the end)."""
    keys = []
    last_end = 0.0
    for w, t0, t1 in wlist:
        ph = g2p(w)
        if not ph: continue
        if t0 - last_end > 0.12 or not keys:
            keys.append((max(0.0, last_end if keys else t0 - 0.05), 0, 1.0))
        ws = [ph_weight(p) for p in ph]
        tot = sum(ws); t = t0
        for p, wgt in zip(ph, ws):
            seg = (t1 - t0) * wgt / tot
            vs = ARPA[p]
            for k, vis in enumerate(vs):
                weight = 1.0 if (p in VOWELS or vis in (1, 2)) else (0.5 if p == "HH" else 0.8)
                keys.append((t + seg * k / len(vs), vis, weight))
            t += seg
        last_end = t1
    keys.append((min(dur, last_end + 0.04), 0, 1.0))
    keys.sort(key=lambda k: k[0])
    flat = []
    for t, vis, wgt in keys:
        flat += [round(float(t), 3), int(vis), round(float(wgt), 2)]
    return flat


def visemes_nonverbal(y, sr, text, dur):
    """Vocal non-verbal (cries, screams, moans, grunts): the vowel of the sound on every energy burst, sil between."""
    ph = [p for w in words(text) for p in g2p(w)] if text else []
    vow = next((p for p in ph if p in VOWELS), "AH")
    first_cons = ph[0] if ph and ph[0] in ("M", "N", "NG") else None
    vis = ARPA[vow][0]
    hop = sr // 100
    r = librosa.feature.rms(y=y, frame_length=hop * 4, hop_length=hop)[0]
    on = r > 0.18 * r.max()
    flat, prev = [], False
    for i, a in enumerate(on):
        t = i * hop / sr
        if a and not prev:
            if first_cons: flat += [round(t, 3), ARPA[first_cons][0], 1.0]
            flat += [round(t + (0.06 if first_cons else 0.0), 3), vis, 1.0]
        elif prev and not a:
            flat += [round(t, 3), 0, 1.0]
        prev = a
    if prev: flat += [round(dur, 3), 0, 1.0]
    return flat


def envelope(y, sr, jaw):
    hop = sr // 30
    r = np.array([np.sqrt(np.mean(y[i:i + hop] ** 2)) for i in range(0, len(y), hop)])
    r = r / (r.max() + 1e-9)
    # fast attack, ~70 ms release (jaw cannot snap shut)
    out, prev = [], 0.0
    for x in r:
        prev = x if x > prev else prev + (x - prev) * 0.4
        out.append(int(round(100 * jaw * prev)))
    return out


# ───────────────────────────────────────────── stage build ─────────────────────────────────────────────
def stage_build():
    db = json.load(open(LINES_JSON)) if os.path.exists(LINES_JSON) else {"lines": []}
    lines = [l for l in db.get("lines", []) if l["voice"] not in voices]
    report = json.load(open(f"{WORK}/report.json")) if os.path.exists(f"{WORK}/report.json") else {}
    for v in voices:
        qa = json.load(open(f"{QA}/{v}.json"))
        picks, rejected, _ = select(v, qa)
        rep = report[v] = {"counts": {}, "missing": [], "picks": {}}
        for f in glob.glob(f"{FINAL}/{v}/*/*.wav"):
            os.remove(f)
        made = {}
        for (c, li), rs in sorted(picks.items()):
            text = CATS[c]["lines"][li][0]
            # verbal = speech categories, or a cry with real words ('Ahh! Oh God, it hurts!'); 'Khh!' / 'Hnngh!' are not
            verbal = CATS[c]["kind"] in ("speech", "speech_soft") or sum(1 for w in words(text) if w in cmu() and not is_interj(w)) >= 2
            if not rs:
                rep["missing"].append(f"{c}/{li} {text!r}: " + "; ".join(f"{k} {','.join(w)}" for k, w in rejected[(c, li)][:6]))
            for r in rs:
                y, sr = sf.read(f"{CAND}/{r['key']}", dtype="float32")
                if r.get("devoice"):
                    y = devoice(y, sr, 0.35 if c == "breath_labored" else 0.12)
                top_db = 45 if CATS[c]["kind"] in ("breath", "moan", "gasp", "speech_soft") else 40
                y, L0 = process(y, sr, c, top_db)
                n = made.get(c, 0); made[c] = n + 1
                outs = [(c, y)]
                if any(c in src for src in DERIVED.values()):
                    for dc, src in DERIVED.items():
                        if c in src:
                            yw, _ = process(wet_layer(librosa.resample(y, orig_sr=SR_OUT, target_sr=sr), sr, zlib.crc32(f"{v}{c}{n}".encode())), sr, dc, 50)
                            outs.append((dc, yw))
                for oc, oy in outs:
                    k = made.get(oc, 0) if oc != c else n
                    if oc != c: made[oc] = k + 1
                    name = f"SW_{v}_{oc}_{k:02d}"
                    d = f"{FINAL}/{v}/{oc}"; os.makedirs(d, exist_ok=True)
                    sf.write(f"{d}/{name}.wav", oy, SR_OUT, subtype="PCM_16")
                    dur = len(oy) / SR_OUT
                    y16 = librosa.resample(oy, orig_sr=SR_OUT, target_sr=16000)
                    vis, hyp = [], ""
                    if oc == c and verbal:
                        heard = words(r["hyp"]) or words(text)   # what the take actually says (QA Whisper large-v3)
                        wl = ctc_align(y16, heard)
                        hyp = " ".join(f"{w}@{a:.2f}-{b:.2f}" for w, a, b in wl)
                        vis = visemes_for_words(wl, dur)
                    elif CATS.get(oc, {}).get("kind") in ("grunt", "cry", "scream", "moan"):
                        vis = visemes_nonverbal(oy, SR_OUT, text, dur)
                    line = dict(id=f"{v}_{oc}_{k:02d}", voice=v, cat=oc, asset=f"/Game/BRHuman/Voice/{v}/{oc}/{name}.{name}",
                                text=text if verbal and oc == c else "", dur=round(dur, 3), verbal=1 if verbal and oc == c else 0,
                                vis=vis, env=envelope(oy, SR_OUT, JAW.get(oc, 0.6)))
                    lines.append(line)
                    rep["picks"][line["id"]] = dict(src=r["key"], heard=r["hyp"], heard_final=hyp, txt=round(r["txt"], 2), spk=round(r["spk"], 3),
                                                    voiced=r["voiced"], f0=round(r["f0med"]), dur=round(dur, 2), lufs_in=round(float(L0), 1), lufs_target=LUFS[oc])
        rep["counts"] = made
        print(f"BUILD {v}: {sum(made.values())} lines {made}; missing {len(rep['missing'])}", flush=True)
        for m in rep["missing"]: print("   MISSING", m)
    lines.sort(key=lambda l: l["id"])
    db = {"_doc": "W8 VOICE (generated by C:/Users/confido_employee/ue_scripts/voice/build_lines.py; do not edit by hand). One entry per "
          "SoundWave: voice (voice.json variantVoice), cat, asset, text (empty for non-verbal), dur s, verbal, vis = flat [t s, viseme 0-14, "
          "weight] (15-viseme set 0 sil 1 PP 2 FF 3 TH 4 DD 5 kk 6 CH 7 SS 8 nn 9 RR 10 aa 11 E 12 ih 13 oh 14 ou; verbal lines from Whisper "
          "large-v3 word timestamps + g2p_en ARPAbet, vocal non-verbal = the sound's vowel per burst, breaths / coughs none), env = 30 Hz RMS "
          "0-100 (peak-normalised x category jaw scale).", "sampleRate": SR_OUT, "lines": lines}
    os.makedirs(os.path.dirname(LINES_JSON), exist_ok=True)
    json.dump(db, open(LINES_JSON, "w"), separators=(",", ":"))
    json.dump(report, open(f"{WORK}/report.json", "w"), indent=1)
    print(f"WROTE {len(lines)} lines -> {LINES_JSON} ({os.path.getsize(LINES_JSON) // 1024} KB)")


if __name__ == "__main__":
    import torch  # noqa: faster-whisper finds cuBLAS through torch's libs
    if stage in ("qa", "all"): stage_qa()
    if stage in ("build", "all"): stage_build()
