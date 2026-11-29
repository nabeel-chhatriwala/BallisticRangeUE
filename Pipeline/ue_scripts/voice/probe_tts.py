"""W8 VOICE probe: what can Qwen3-TTS VoiceDesign do for screams / grunts / breaths? -> work/probe/*.wav"""
import os, sys, time
import numpy as np, soundfile as sf, torch
from qwen_tts import Qwen3TTSModel
OUT = os.path.expanduser("~/.cache/ue_destruction/wave8/voice/work/probe"); os.makedirs(OUT, exist_ok=True)
V = ("A young man in his mid-twenties with a light, slightly nasal tenor voice and a general American accent.")
P = [
 ("plead", "Don't shoot! Please! Please, don't shoot!", "Terrified, begging desperately, voice cracking and shaking with fear, on the edge of tears."),
 ("alarm", "Whoa, whoa! Hey!", "Startled and suddenly scared, sharp, loud, high-pitched."),
 ("grunt", "Ugh!", "A short, sharp involuntary grunt of sudden pain, like being punched, not a word."),
 ("cry", "Aaaaagh! Aaagh!", "Screaming in agony, raw, loud, a real cry of severe pain, not words."),
 ("scream", "Aaaaaaaaaaaah!", "A long, loud, terrified scream at the top of his lungs."),
 ("pant", "Hah... hah... hah... hah... hah... hah...", "Heavy, fast panting breaths after sprinting, out of breath, no voice, only breathing."),
 ("moan", "Ohhh... nnnhhh... ohhh...", "Very weak, faint moaning of a dying man, barely conscious, breathy and fading."),
 ("gasp", "Hhhh... hhh... hhhh.", "Weak, shallow, ragged gasping breaths, struggling to breathe, almost silent."),
 ("help", "Somebody... help me... please...", "Weak, hoarse, in great pain, gasping between words, fading."),
]
m = Qwen3TTSModel.from_pretrained("Qwen/Qwen3-TTS-12Hz-1.7B-VoiceDesign", device_map="cuda:0", dtype=torch.bfloat16)
K = 3
for key, text, emo in P:
    t0 = time.time(); torch.manual_seed(1234)
    wavs, sr = m.generate_voice_design(text=[text]*K, instruct=[f"{V} Delivery: {emo}"]*K, language="English", do_sample=True, temperature=0.9, top_p=0.95)
    for k, w in enumerate(wavs): sf.write(f"{OUT}/{key}_{k}.wav", np.asarray(w, dtype=np.float32), sr)
    print(key, sr, [round(len(w)/sr, 2) for w in wavs], "gen %.1fs" % (time.time()-t0), flush=True)
