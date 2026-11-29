"""W8 VOICE: one spectrogram + waveform + loudness-envelope + viseme sheet per category over all voices (final WAVs).
usage: venv/bin/python sheets.py <outdir> [cats=a,b]"""
import sys, os, glob, json, numpy as np, soundfile as sf
import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
import pyloudnorm as pyln
OUT = sys.argv[1]; os.makedirs(OUT, exist_ok=True)
args = dict(a.split("=", 1) for a in sys.argv[2:])
FINAL = "/mnt/c/Users/confido_employee/ue_scripts/voice/final"
LJ = os.path.expanduser("~/.cache/ue_destruction/overlay/voice/Config/BRData/Human/voice_lines.json")
lines = {l["id"]: l for l in json.load(open(LJ))["lines"]}
cats = args.get("cats", ",".join(sorted({l["cat"] for l in lines.values()}))).split(",")
stats = {}
for c in cats:
    fs = sorted(glob.glob(f"{FINAL}/*/{c}/*.wav"))
    if not fs: continue
    cols = 4; rows = (len(fs) + cols - 1) // cols
    fig, ax = plt.subplots(rows, cols, figsize=(4.2 * cols, 2.0 * rows), squeeze=False)
    st = []
    for a, f in zip(ax.flat, fs):
        y, sr = sf.read(f, dtype="float32")
        lid = os.path.basename(f)[3:-4]; L = lines.get(lid, {})
        m = pyln.Meter(sr, block_size=min(0.4, len(y) / sr * 0.5))
        lu = m.integrated_loudness(y)
        pk = 20 * np.log10(np.abs(y).max() + 1e-9)
        st.append(dict(id=lid, dur=len(y) / sr, lufs=lu, peak=pk))
        a.specgram(y, NFFT=1024, Fs=sr, noverlap=768, cmap="magma", vmin=-120, vmax=-20)
        a.set_ylim(0, 12000)
        t = np.arange(len(y)) / sr
        a.plot(t, 6000 + y * 5500, color="w", lw=0.3, alpha=0.6)
        env = L.get("env", [])
        a.plot(np.arange(len(env)) / 30.0, np.array(env) * 110, color="c", lw=1.0)
        vis = L.get("vis", [])
        for i in range(0, len(vis), 3):
            a.axvline(vis[i], color="lime" if vis[i + 1] else "grey", lw=0.5, alpha=0.7)
        a.set_title(f"{lid} {len(y)/sr:.2f}s {lu:.1f} LUFS pk {pk:.1f}\n{L.get('text','')[:44]}", fontsize=7)
        a.tick_params(labelsize=6)
    for a in ax.flat[len(fs):]: a.axis("off")
    plt.tight_layout(); plt.savefig(f"{OUT}/sheet_{c}.png", dpi=50); plt.close(fig)
    lus = np.array([s["lufs"] for s in st]); pks = np.array([s["peak"] for s in st])
    stats[c] = dict(n=len(st), lufs_mean=round(float(np.mean(lus)), 1), lufs_sd=round(float(np.std(lus)), 2), peak_max=round(float(pks.max()), 1),
                    dur_mean=round(float(np.mean([s["dur"] for s in st])), 2))
    print(c, stats[c], flush=True)
json.dump(stats, open(f"{OUT}/loudness_stats.json", "w"), indent=1)
