"""W8 VOICE: quick acoustic analysis of WAVs (Whisper text, F0, voicing, loudness) + spectrogram sheet.
usage: ~/dubbing/.venv/bin/python analyze.py <out.png> <wav...>"""
import sys, os, numpy as np, soundfile as sf, librosa, torch
import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
from faster_whisper import WhisperModel
out = sys.argv[1]; files = sys.argv[2:]
wm = WhisperModel(os.path.expanduser("~/dubbing/models/faster-whisper-large-v3"), device="cuda", compute_type="float16")
n = len(files); cols = 3; rows = (n + cols - 1) // cols
fig, ax = plt.subplots(rows, cols, figsize=(6 * cols, 2.6 * rows), squeeze=False)
for a, f in zip(ax.flat, files):
    y, sr = sf.read(f, dtype="float32")
    if y.ndim > 1: y = y.mean(1)
    y16 = librosa.resample(y, orig_sr=sr, target_sr=16000)
    segs, _ = wm.transcribe(y16, language="en", beam_size=5)
    hyp = " ".join(s.text for s in segs).strip()
    f0, vf, vp = librosa.pyin(y16, fmin=60, fmax=1000, sr=16000, frame_length=1024)
    rms = librosa.feature.rms(y=y16, frame_length=640, hop_length=320)[0]
    act = rms > 0.1 * rms.max()
    voiced = np.nanmean(vf[:len(act)][act[:len(vf)]]) if act.any() else 0
    f0v = f0[~np.isnan(f0)]
    stat = f"{len(y)/sr:.2f}s peak {20*np.log10(np.abs(y).max()+1e-9):.0f}dB voiced {voiced:.2f} F0 med {np.median(f0v) if len(f0v) else 0:.0f} p90 {np.percentile(f0v,90) if len(f0v) else 0:.0f}"
    print(f"{os.path.basename(f):22s} {stat} | {hyp!r}", flush=True)
    S = librosa.amplitude_to_db(np.abs(librosa.stft(y, n_fft=1024, hop_length=256)), ref=np.max)
    a.imshow(S, origin="lower", aspect="auto", cmap="magma", vmin=-80, vmax=0, extent=[0, len(y)/sr, 0, sr/2])
    t = np.arange(len(f0)) * 512 / 16000
    a.plot(t, f0 * 4, "c.", ms=1.5)  # F0 x4 so it is visible
    a.set_ylim(0, min(sr/2, 12000)); a.set_title(f"{os.path.basename(f)} | {stat}\n{hyp[:70]}", fontsize=7)
for a in ax.flat[n:]: a.axis("off")
plt.tight_layout(); plt.savefig(out, dpi=55)
