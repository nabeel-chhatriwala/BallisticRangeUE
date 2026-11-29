"""W8 VOICE: candidate takes with Qwen3-TTS VoiceDesign -> ~/.cache/ue_destruction/wave8/voice/work/cand/<voice>/<cat>/<i>_<k>.wav
usage: <qwentts venv>/bin/python gen_tts.py [voices=m01,f01] [cats=plead,scream] [K=n]   (skips lines that already have takes)"""
import os, sys, time, zlib
import numpy as np, soundfile as sf, torch
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from voice_spec import VOICES, CATS
from qwen_tts import Qwen3TTSModel
args = dict(a.split("=", 1) for a in sys.argv[1:])
voices = args.get("voices", ",".join(VOICES)).split(",")
cats = args.get("cats", ",".join(CATS)).split(",")
ROOT = os.path.expanduser("~/.cache/ue_destruction/wave8/voice/work/cand")
m = Qwen3TTSModel.from_pretrained("Qwen/Qwen3-TTS-12Hz-1.7B-VoiceDesign", device_map="cuda:0", dtype=torch.bfloat16)
t00 = time.time(); n = 0
for v in voices:
    for c in cats:
        spec = CATS[c]; K = int(args.get("K", spec["k"]))
        d = f"{ROOT}/{v}/{c}"; os.makedirs(d, exist_ok=True)
        for i, (text, delivery) in enumerate(spec["lines"]):
            if os.path.exists(f"{d}/{i}_0.wav"):
                continue
            instruct = f"{VOICES[v]['desc']} Delivery: {delivery}"
            torch.manual_seed(zlib.crc32(f"{v}/{c}/{i}".encode()))
            t0 = time.time()
            wavs, sr = m.generate_voice_design(text=[text] * K, instruct=[instruct] * K, language="English", do_sample=True,
                                               temperature=0.9, top_p=0.95, max_new_tokens=int(spec["maxs"] * 1.6 * 12.5) + 6)
            for k, w in enumerate(wavs):
                sf.write(f"{d}/{i}_{k}.wav", np.asarray(w, dtype=np.float32), sr)
            n += K
            print(f"{v} {c} {i} {text!r} -> {[round(len(w) / sr, 2) for w in wavs]} {time.time() - t0:.1f}s", flush=True)
print(f"GEN DONE {n} takes in {time.time() - t00:.0f}s", flush=True)
