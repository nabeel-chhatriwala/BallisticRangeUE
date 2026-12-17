"""W13 VOICE: processing + lip-sync data (CPU; run with spec.QA_VENV).
usage: build.py campaign   WORK/picked/<id>.wav -> final/<speaker>/SW_<id>.wav + overlay Config/BRData/Campaign/dialogue_audio.json
       build.py human      WORK/human_picks.json -> final_human/<voice>/<cat>/SW_<voice>_<cat>_<nn>.wav + overlay voice.json /
                           voice_lines.json (real-tree files + the new categories; wave-8 entries untouched)
       build.py sfx        squelch in / out waves (text-only radio lines)
Campaign chain: trim, 70 Hz high-pass, 48 kHz, voiceBase pitch baked (voice.json voices.<base>.pitch, so the wave sounds like the
variant's in-game voice), then per channel:
  radio    band-pass 300-3400 Hz (4th order), RMS compressor 4:1, tanh saturation, band-pass again, carrier hiss -42 dB,
           squelch key-up (click + 0.11 s noise) and squelch tail (0.2 s noise burst + click); -19 LUFS
  news     90 Hz HP, +2.5 dB presence peak at 3.2 kHz, 2.5:1 compression; -20 LUFS
  briefing / world / player: clean; -20 / -17 / -16 LUFS
Visemes: wav2vec2 CTC forced alignment of the script words on the clean wave (wave-8 build_lines.ctc_align) -> g2p_en ARPAbet ->
15 visemes; loudness envelope 30 Hz 0-100 (radio: shifted by the key-up lead). Incremental: an entry whose generation key, channel
and build version did not change and whose wave exists is kept."""
import glob, json, os, sys, zlib
import numpy as np, soundfile as sf, librosa, torch  # noqa: F401
import scipy.signal as sps
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import spec
from human_spec import HUMAN_CATS, JAW as HJAW, LUFS as HLUFS, CAT_CFG
_argv = sys.argv; sys.argv = [_argv[0]]
sys.path.insert(0, "/mnt/c/Users/confido_employee/ue_scripts/voice")
import build_lines as W8   # noqa: E402  (ctc_align, visemes_for_words, envelope)
sys.argv = _argv

W = spec.WORK
SR = spec.SR_OUT
BUILD_VERSION = 1
AUDIO_JSON = f"{spec.OVERLAY}/Config/BRData/Campaign/dialogue_audio.json"
RUNTIME_SETTINGS = {
    "_doc": "UBRCampaignDialogue tunables (written by build.py from its RUNTIME_SETTINGS). relayM: a world line whose speaker is farther "
            "than this from the listener plays 2D (PA relay) while the face lip-syncs. gapS: silence between queued lines. barkMaxWaitS: "
            "a _bark_ line that cannot start within this is dropped. channelVolume: per-channel trims on top of the loudness targets.",
    "textBaseS": 0.9, "textPerCharS": 0.065, "gapS": 0.3, "barkMaxWaitS": 2.5, "relayM": 30.0, "relayVolume": 0.8, "worldPriority": 0.8,
    "subFadeInS": 0.12, "subHoldS": 0.5, "subFadeOutS": 0.35, "radioLipSync": True, "squelchTextOnly": True,
    "channelVolume": {"radio": 1.0, "news": 0.95, "briefing": 1.0, "player": 1.0, "world": 1.0},
    "soundClass": "/Game/BRCampaign/Voice/SC_BRCampaignVoice.SC_BRCampaignVoice",
    "squelchIn": "/Game/BRCampaign/Voice/Sfx/SW_squelch_in.SW_squelch_in",
    "squelchOut": "/Game/BRCampaign/Voice/Sfx/SW_squelch_out.SW_squelch_out",
}


# ── dsp ──────────────────────────────────────────────────────────────────────────────────────────────────────────────
def lufs(y):
    import pyloudnorm as pyln
    try:
        return pyln.Meter(SR, block_size=min(0.4, max(0.1, len(y) / SR * 0.5))).integrated_loudness(y)
    except Exception:
        return 20 * np.log10(np.sqrt(np.mean(y ** 2)) + 1e-9) - 0.7


def to_lufs(y, target):
    L = lufs(y)
    y = y * (10 ** ((target - L) / 20) if np.isfinite(L) else 1.0)
    a = np.abs(y)
    C, K = 0.89, 0.534      # -1 dBFS ceiling, soft knee from -5.4 dBFS (same limiter as wave 8)
    y = np.where(a > K, np.sign(y) * (K + (C - K) * np.tanh((a - K) / (C - K))), y)
    return y.astype(np.float32), L


def trim(y, sr, top_db=40):
    _, (i0, i1) = librosa.effects.trim(y, top_db=top_db, frame_length=512, hop_length=128)
    return y[max(0, i0 - int(0.04 * sr)): min(len(y), i1 + int(0.12 * sr))]


def clean48(path, pitch=1.0, top_db=40):
    y, sr = sf.read(path, dtype="float32")
    if y.ndim > 1: y = y.mean(axis=1)
    y = trim(y, sr, top_db)
    y = y - np.mean(y)
    b, a = sps.butter(2, 70 / (sr / 2), "high")
    y = sps.filtfilt(b, a, y).astype(np.float32)
    # pitch bake: the in-game voice plays this variant at `pitch` (UE resampling: F0 and formants together); a wave resampled from
    # sr*pitch to SR and played at 1.0 sounds exactly like that
    y = librosa.resample(y, orig_sr=sr * pitch, target_sr=SR, res_type="soxr_hq").astype(np.float32)
    n_in, n_out = int(0.004 * SR), int(0.03 * SR)
    y[:n_in] *= np.linspace(0, 1, n_in); y[-n_out:] *= np.linspace(1, 0, n_out)
    return y


def compressor(x, thresh_db, ratio, att_s=0.005, rel_s=0.08):
    env = np.abs(x)
    a_a, a_r = np.exp(-1 / (att_s * SR)), np.exp(-1 / (rel_s * SR))
    e = np.zeros_like(env); prev = 0.0
    for i, v in enumerate(env):
        c = a_a if v > prev else a_r
        prev = c * prev + (1 - c) * v
        e[i] = prev
    db = 20 * np.log10(e + 1e-9)
    gr = np.where(db > thresh_db, (thresh_db - db) * (1 - 1 / ratio), 0.0)
    return x * 10 ** (gr / 20)


def peaking(x, f0, gain_db, q):
    A = 10 ** (gain_db / 40); w0 = 2 * np.pi * f0 / SR; al = np.sin(w0) / (2 * q)
    b = [1 + al * A, -2 * np.cos(w0), 1 - al * A]; a = [1 + al / A, -2 * np.cos(w0), 1 - al / A]
    return sps.lfilter(np.array(b) / a[0], np.array(a) / a[0], x)


def noise_burst(n, rng, lo=500, hi=4000):
    z = rng.standard_normal(n)
    return sps.sosfilt(sps.butter(2, [lo, hi], btype="band", fs=SR, output="sos"), z)


def squelch_in(rng, rms):
    R = spec.RADIO
    n = int(R["lead_s"] * SR)
    s = noise_burst(n, rng, 800, 3800) * np.exp(-np.arange(n) / (0.025 * SR)) * rms * 0.55
    s[:int(0.002 * SR)] += rng.uniform(-1, 1, int(0.002 * SR)) * rms * 2.5      # key-up click
    return s


def squelch_out(rng, rms):
    R = spec.RADIO
    n = int(R["tail_s"] * SR)
    t = np.arange(n) / SR
    env = np.minimum(1, t / 0.008) * np.where(t < R["tail_s"] - 0.03, 1.0, np.exp(-(t - (R["tail_s"] - 0.03)) / 0.008))
    s = noise_burst(n, rng, 400, 4500) * env * rms * 1.1                          # carrier drop: the squelch tail ("kssh")
    s[-int(0.002 * SR):] += rng.uniform(-1, 1, int(0.002 * SR)) * rms * 1.5
    return s


def radio(y, seed):
    R = spec.RADIO; rng = np.random.default_rng(seed)
    sos = sps.butter(4, [R["lo"], R["hi"]], btype="band", fs=SR, output="sos")
    x = sps.sosfilt(sos, y)
    x = x / (np.abs(x).max() + 1e-9) * 0.6
    x = compressor(x, R["comp_thresh_db"], R["comp_ratio"])
    x = x / (np.abs(x).max() + 1e-9)
    x = np.tanh(R["drive"] * x) / np.tanh(R["drive"])
    x = sps.sosfilt(sps.butter(2, [R["lo"] * 0.85, R["hi"] * 1.1], btype="band", fs=SR, output="sos"), x)
    rms = np.sqrt(np.mean(x ** 2)) + 1e-9
    lead, tail = squelch_in(rng, rms), squelch_out(rng, rms)
    out = np.concatenate([lead, x, tail])
    out += noise_burst(len(out), rng, 300, 3400) * rms * 10 ** (R["noise_db"] / 20) / 0.3
    return out.astype(np.float32), len(lead)


def news(y):
    x = sps.sosfilt(sps.butter(2, 90, btype="high", fs=SR, output="sos"), y)
    x = peaking(x, 3200, 2.5, 1.0)
    x = x / (np.abs(x).max() + 1e-9) * 0.7
    return compressor(x, -20, 2.5, 0.008, 0.12).astype(np.float32)


def align_words(text):
    import re
    return re.sub(r"[^a-z' ]", " ", text.lower().replace("-", " ")).split()


# ── campaign ─────────────────────────────────────────────────────────────────────────────────────────────────────────
def campaign():
    plan = json.load(open(f"{W}/plan.json"))
    status = json.load(open(f"{W}/lines_status.json")) if os.path.exists(f"{W}/lines_status.json") else {}
    old = json.load(open(AUDIO_JSON)) if os.path.exists(AUDIO_JSON) else {"lines": {}}
    out, made, kept, skipped = {}, [], 0, []
    chars = spec.characters()
    for lid, P in sorted(plan.items()):
        st = status.get(lid)
        sp = P["speaker"]
        # versioned asset name: a changed line becomes a NEW SoundWave, so the import never has to overwrite a package that a running
        # game (another agent's test) holds open; the old one is deleted as stale (retried later if it is still locked)
        name = f"SW_{lid}_{P['hash'][:6]}"
        wav = f"{spec.FINAL}/{sp}/{name}.wav"
        gen = f"{P['hash']}|{P['channel']}|b{BUILD_VERSION}"
        o = old["lines"].get(lid)
        if o and o.get("gen") == gen and os.path.exists(wav) and st and st.get("hash") == P["hash"]:
            out[lid] = dict(o, hash=P["thash"]); kept += 1
            if o.get("qa", {}).get("passed") is False and st.get("pass"):   # re-scored transcript (metric fix): same wave, now passing
                out[lid]["qa"] = dict(o["qa"], match=st["match"], passed=True)
            continue
        if not st or st.get("hash") != P["hash"] or not os.path.exists(f"{W}/picked/{lid}.wav"):
            skipped.append((lid, "no take")); continue
        if not st["pass"] and st["match"] < 0.85:
            skipped.append((lid, f"match {st['match']} heard {st['heard']!r}")); continue
        base = chars.get(sp, {}).get("voiceBase")
        pitch = spec.voice_pitch(base) if base else 1.0
        y = clean48(f"{W}/picked/{lid}.wav", pitch)
        # visemes + loudness on the clean wave (script words when the take matched, else what Whisper heard)
        y16 = librosa.resample(y, orig_sr=SR, target_sr=16000)
        words = align_words(P["text"] if st["match"] >= 0.9 else st["heard"])
        wl = W8.ctc_align(y16, words)
        vis = W8.visemes_for_words(wl, len(y) / SR)
        env = W8.envelope(y, SR, 0.9)
        ch = P["channel"]
        lead = 0
        if ch == "radio":
            y, lead = radio(y, zlib.crc32(lid.encode()))
        elif ch == "news":
            y = news(y)
        y, L0 = to_lufs(y, spec.LUFS.get(ch, -18.0))
        if lead:
            ls = lead / SR
            vis = [round(v + ls, 3) if i % 3 == 0 else v for i, v in enumerate(vis)]
            env = [0] * int(round(ls * 30)) + env
        os.makedirs(os.path.dirname(wav), exist_ok=True)
        sf.write(wav, y, SR, subtype="PCM_16")
        out[lid] = dict(asset=f"/Game/BRCampaign/Voice/{sp}/{name}.{name}", dur=round(len(y) / SR, 3), hash=P["thash"], gen=gen, speaker=sp,
                        channel=ch, style=P["style"], att=spec.att_for(P), gain=1.0, qa=dict(match=st["match"], spk=st["spk"], passed=st["pass"]),
                        vis=vis, env=env)
        made.append(lid)
    # stale waves (lines removed / renamed)
    want = {f"{spec.FINAL}/{P['speaker']}/" + out[l]["asset"].split("/")[-1].split(".")[0] + ".wav" for l, P in plan.items() if l in out}
    stale = [f for f in glob.glob(f"{spec.FINAL}/*/SW_*.wav") if f not in want and "/Sfx/" not in f]
    for f in stale: os.remove(f)
    doc = ("W13 VOICE (generated by C:/Users/confido_employee/ue_scripts/campaign_voice/build.py; never edit by hand). lines: id -> asset "
           "(SoundWave), dur s, hash (FNV-1a of speaker|words: a text edit makes the entry 'stale' -> text-only until the pipeline reruns), "
           "gen (pipeline key), channel / style, att (3D profile of world lines), vis = flat [t s, viseme 0-14, weight] (wav2vec2 CTC "
           "alignment + g2p_en), env = 30 Hz loudness 0-100, qa = Whisper match / WavLM similarity of the chosen take.")
    js = {"_doc": doc, "version": 1, "sampleRate": SR, "settings": RUNTIME_SETTINGS, "lines": out}
    os.makedirs(os.path.dirname(AUDIO_JSON), exist_ok=True)
    tmp = AUDIO_JSON + ".tmp"
    json.dump(js, open(tmp, "w"), separators=(",", ":"))
    os.replace(tmp, AUDIO_JSON)
    tot = sum(v["dur"] for v in out.values())
    print(f"BUILD CAMPAIGN: {len(out)}/{len(plan)} lines with audio ({len(made)} built, {kept} kept, {len(skipped)} without audio, "
          f"{len(stale)} stale waves removed), {tot:.0f} s -> {AUDIO_JSON} ({os.path.getsize(AUDIO_JSON) // 1024} KB)")
    for s in skipped: print("   NO AUDIO", s)


def sfx():
    rng = np.random.default_rng(7)
    d = f"{spec.FINAL}/Sfx"; os.makedirs(d, exist_ok=True)
    rms = 0.12
    a = np.concatenate([squelch_in(rng, rms), np.zeros(int(0.02 * SR))])
    b = squelch_out(rng, rms)
    sf.write(f"{d}/SW_squelch_in.wav", np.clip(a, -0.9, 0.9).astype(np.float32), SR, subtype="PCM_16")
    sf.write(f"{d}/SW_squelch_out.wav", np.clip(b, -0.9, 0.9).astype(np.float32), SR, subtype="PCM_16")
    print("SFX squelch in / out written")


# ── human categories ─────────────────────────────────────────────────────────────────────────────────────────────────
def human():
    picks = json.load(open(f"{W}/human_picks.json"))
    R = spec.PROJ
    vl = json.load(open(f"{R}/Config/BRData/Human/voice_lines.json"))
    keep = [l for l in vl["lines"] if l["cat"] not in HUMAN_CATS]
    new, dropped = [], []
    for f in glob.glob(f"{spec.FINAL_HUMAN}/*/*/*.wav"): os.remove(f)
    for v, cats in sorted(picks.items()):
        for c, rows in sorted(cats.items()):
            for i, r in sorted(rows.items(), key=lambda kv: int(kv[0])):
                if not r["passed"] and r["match"] < 0.8:
                    dropped.append((v, c, r["text"], r["heard"])); continue
                y = clean48(f"{W}/human/{r['key']}", 1.0)
                y, _ = to_lufs(y, HLUFS[c])
                name = f"SW_{v}_{c}_{int(i):02d}"
                d = f"{spec.FINAL_HUMAN}/{v}/{c}"; os.makedirs(d, exist_ok=True)
                sf.write(f"{d}/{name}.wav", y, SR, subtype="PCM_16")
                y16 = librosa.resample(y, orig_sr=SR, target_sr=16000)
                wl = W8.ctc_align(y16, align_words(r["text"] if r["match"] >= 0.9 else r["heard"]))
                new.append(dict(id=f"{v}_{c}_{int(i):02d}", voice=v, cat=c, asset=f"/Game/BRHuman/Voice/{v}/{c}/{name}.{name}", text=r["text"],
                                dur=round(len(y) / SR, 3), verbal=1, vis=W8.visemes_for_words(wl, len(y) / SR), env=W8.envelope(y, SR, HJAW[c])))
    lines = sorted(keep + new, key=lambda l: l["id"])
    vl["lines"] = lines
    od = f"{spec.OVERLAY}/Config/BRData/Human"; os.makedirs(od, exist_ok=True)
    json.dump(vl, open(f"{od}/voice_lines.json.tmp", "w"), separators=(",", ":"))
    os.replace(f"{od}/voice_lines.json.tmp", f"{od}/voice_lines.json")
    # voice.json: insert the category entries as text (keeps the hand formatting of the file)
    txt = open(f"{R}/Config/BRData/Human/voice.json").read()
    for c, cfg in CAT_CFG.items():
        if f'"{c}":' in txt: continue
        entry = f'  "{c}": {json.dumps(cfg)},'
        anchor = '  "agonal":'
        i = txt.index(anchor, txt.index('"categories"'))
        txt = txt[:i] + entry + "\n" + txt[i:]
    json.loads(txt)
    open(f"{od}/voice.json", "w").write(txt)
    per = {}
    for l in new: per.setdefault(l["voice"], {}).setdefault(l["cat"], 0); per[l["voice"]][l["cat"]] += 1
    print(f"BUILD HUMAN: {len(new)} new lines ({len(keep)} wave-8 lines kept) {per}; dropped {len(dropped)}")
    for d in dropped: print("   DROPPED", d)


if __name__ == "__main__":
    {"campaign": campaign, "human": human, "sfx": sfx}[sys.argv[1]]()
