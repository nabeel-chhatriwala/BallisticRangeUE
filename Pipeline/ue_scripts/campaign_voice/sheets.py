"""W13 VOICE evidence: one representative line per speaker / channel (spectrogram, 30 Hz loudness envelope, viseme keys) +
QA statistics of every voiced line -> wave13/voice/shots/audio_sheet.png, qa_stats.json."""
import json, os, sys, collections, numpy as np, soundfile as sf, librosa, librosa.display, matplotlib
matplotlib.use("Agg"); import matplotlib.pyplot as plt
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import spec
OUT = os.path.expanduser("~/.cache/ue_destruction/wave13/voice/shots")
A = json.load(open(f"{spec.OVERLAY}/Config/BRData/Campaign/dialogue_audio.json"))["lines"]
pick = {}
for lid, e in sorted(A.items()):
    k = (e["speaker"], e["channel"])
    if k not in pick or abs(e["dur"] - 5) < abs(A[pick[k]]["dur"] - 5): pick[k] = lid
keys = sorted(pick)
fig, axs = plt.subplots(len(keys), 1, figsize=(12, 1.9 * len(keys)))
for ax, k in zip(axs, keys):
    lid = pick[k]; e = A[lid]
    y, sr = sf.read(f"{spec.FINAL}/{e['speaker']}/SW_{lid}.wav")
    D = librosa.amplitude_to_db(np.abs(librosa.stft(y, n_fft=2048, hop_length=512)), ref=np.max)
    librosa.display.specshow(D, sr=sr, hop_length=512, x_axis="time", y_axis="log", ax=ax, vmin=-80, cmap="magma")
    t = np.arange(len(e["env"])) / 30.0
    ax2 = ax.twinx(); ax2.plot(t, e["env"], color="cyan", lw=1); ax2.set_ylim(0, 110); ax2.set_yticks([])
    vis = e["vis"]
    for i in range(0, len(vis), 3):
        if vis[i + 1]: ax2.axvline(vis[i], color="lime", lw=0.4, alpha=0.6)
    ax.set_title(f"{k[0]} / {k[1]}: {lid} ({e['dur']:.1f} s, match {e['qa']['match']}, spk {e['qa']['spk']}) - cyan = loudness env, green = viseme keys", fontsize=8)
    ax.set_xlabel(""); ax.set_ylabel("Hz", fontsize=7); ax.tick_params(labelsize=6)
plt.tight_layout(); plt.savefig(f"{OUT}/audio_sheet.png", dpi=60)
st = collections.defaultdict(list)
for lid, e in A.items(): st[e["speaker"]].append(e)
stats = {sp: dict(lines=len(v), seconds=round(sum(x["dur"] for x in v), 1), match_mean=round(float(np.mean([x["qa"]["match"] for x in v])), 3),
                  passed=sum(x["qa"]["passed"] for x in v), spk_mean=round(float(np.mean([x["qa"]["spk"] for x in v])), 3),
                  spk_min=round(float(min(x["qa"]["spk"] for x in v)), 3)) for sp, v in sorted(st.items())}
allv = list(A.values())
summ = dict(lines=len(allv), seconds=round(sum(x["dur"] for x in allv), 1), passed=sum(x["qa"]["passed"] for x in allv),
            match_mean=round(float(np.mean([x["qa"]["match"] for x in allv])), 3), not_passed=[l for l, x in A.items() if not x["qa"]["passed"]])
json.dump(dict(summary=summ, per_speaker=stats), open(f"{OUT}/qa_stats.json", "w"), indent=1)
print(json.dumps(summ)); [print(k, v) for k, v in stats.items()]
