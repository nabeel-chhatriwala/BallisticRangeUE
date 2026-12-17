"""W13 VOICE: Qwen3-TTS generation (GPU; run with spec.QWEN_VENV through br-job --kind render --area voice).
usage: gen.py refs                      VoiceDesign: N reference takes per character x style -> WORK/refs/<char>/<style>/<k>.wav
       gen.py lines [round=r] [K=4]     Base ICL clone from the chosen designed reference -> WORK/takes/<id>/<k>.wav
                                         (ids from WORK/plan.json that have no passing take yet; round r = takes 4r..4r+3)
       gen.py human [voices=..] [cats=..] VoiceDesign, new human-voice categories -> WORK/human/<voice>/<cat>/<i>_<k>.wav
Skips whatever already exists (resumable)."""
import json, os, shutil, sys, time, zlib
import numpy as np, soundfile as sf, torch
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import spec
from human_spec import HUMAN_CATS

args = dict(a.split("=", 1) for a in sys.argv[2:] if "=" in a)
mode = sys.argv[1]
W = spec.WORK
NREF = int(args.get("N", 8))
GEN = dict(do_sample=True, temperature=0.8, top_k=50, top_p=1.0, repetition_penalty=1.05)


def load(name):
    """From the local HF snapshot (no hub round trips: they time out on this network and fail in offline mode)."""
    import glob as _g
    from qwen_tts import Qwen3TTSModel
    snaps = sorted(_g.glob(os.path.expanduser(f"~/.cache/huggingface/hub/models--Qwen--Qwen3-TTS-12Hz-1.7B-{name}/snapshots/*/config.json")))
    path = os.path.dirname(snaps[-1]) if snaps else f"Qwen/Qwen3-TTS-12Hz-1.7B-{name}"
    return Qwen3TTSModel.from_pretrained(path, device_map="cuda:0", dtype=torch.bfloat16)


def max_tokens(text, mult=2.0):
    words = max(1, len(text.split()))
    secs = words / 2.3 + 1.0
    return int(secs * mult * 12.5) + 24


def refs():
    """extra=char:style,... adds NREF more candidates to those folders (current design text, new seed)."""
    m = load("VoiceDesign")
    n = 0
    extra = {tuple(x.split(":")) for x in args.get("extra", "").split(",") if ":" in x}
    for c, d in spec.CHARACTERS.items():
        for style in ("calm", "urgent"):
            if style not in d:
                continue
            text = d["ref_text"] if style == "calm" else d.get("urgent_text", d["ref_text"])
            out = f"{W}/refs/{c}/{style}"
            have = len([f for f in os.listdir(out) if f[0].isdigit()]) if os.path.isdir(out) else 0
            off = have if (c, style) in extra else 0
            if not (c, style) in extra and os.path.exists(f"{out}/{NREF - 1}.wav"):
                continue
            os.makedirs(out, exist_ok=True)
            instruct = f"{d['design']} Delivery: {d[style]}"
            torch.manual_seed(zlib.crc32(f"ref/{c}/{style}/{spec.DESIGN_VERSION}/{off}".encode()))
            t0 = time.time()
            wavs, sr = m.generate_voice_design(text=[text] * NREF, instruct=[instruct] * NREF, language="English",
                                               max_new_tokens=max_tokens(text, 2.2), **GEN)
            for k, w in enumerate(wavs):
                sf.write(f"{out}/{off + k}.wav", np.asarray(w, dtype=np.float32), sr)
            json.dump(dict(text=text, instruct=instruct), open(f"{out}/meta.json", "w"), indent=1)
            n += NREF
            print(f"REF {c}/{style}: {[round(len(w) / sr, 1) for w in wavs]} {time.time() - t0:.1f}s", flush=True)
    print(f"REFS DONE {n} takes", flush=True)


def lines():
    rnd = int(args.get("round", 0)); K = int(args.get("K", 4))
    plan = json.load(open(f"{W}/plan.json"))
    chosen = json.load(open(f"{W}/refs/chosen.json"))
    status = json.load(open(f"{W}/lines_status.json")) if os.path.exists(f"{W}/lines_status.json") else {}
    todo = []
    for lid, P in plan.items():
        st = status.get(lid)
        if st and st.get("hash") == P["hash"] and st.get("pass"):
            continue
        d = f"{W}/takes/{lid}"
        # text / voice changed since the takes were made: start over
        if os.path.exists(f"{d}/hash.txt") and open(f"{d}/hash.txt").read().strip() != P["hash"]:
            shutil.rmtree(d)
        if os.path.exists(f"{d}/{rnd * K + K - 1}.wav"):
            continue
        todo.append(lid)
    print(f"LINES round {rnd}: {len(todo)} to generate", flush=True)
    if not todo:
        return
    m = load("Base")
    prompts = {}
    t00 = time.time()
    for lid in todo:
        P = plan[lid]
        key = f"{P['speaker']}/{P['style']}"
        if key not in prompts:
            ref = chosen[P["speaker"]][P["style"]]
            y, sr = sf.read(ref["wav"], dtype="float32")
            prompts[key] = m.create_voice_clone_prompt(ref_audio=(y, sr), ref_text=ref["text"], x_vector_only_mode=False)
        d = f"{W}/takes/{lid}"
        os.makedirs(d, exist_ok=True)
        open(f"{d}/hash.txt", "w").write(P["hash"])
        torch.manual_seed(zlib.crc32(f"{lid}/{P['hash']}/{rnd}".encode()))
        t0 = time.time()
        wavs, sr = m.generate_voice_clone(text=[P["tts_text"]] * K, language="English", voice_clone_prompt=prompts[key] * K,
                                          max_new_tokens=max_tokens(P["tts_text"]), **GEN)
        for k, w in enumerate(wavs):
            sf.write(f"{d}/{rnd * K + k}.wav", np.asarray(w, dtype=np.float32), sr)
        print(f"{lid} [{key}] {[round(len(w) / sr, 2) for w in wavs]} {time.time() - t0:.1f}s", flush=True)
    print(f"LINES DONE round {rnd}: {len(todo)} lines in {time.time() - t00:.0f}s", flush=True)


def human():
    voices = args.get("voices", ",".join(spec.W8_VOICES)).split(",")
    cats = args.get("cats", ",".join(HUMAN_CATS)).split(",")
    m = load("VoiceDesign")
    t00 = time.time(); n = 0
    for v in voices:
        for c in cats:
            cs = HUMAN_CATS[c]; K = int(args.get("K", cs["k"]))
            d = f"{W}/human/{v}/{c}"
            os.makedirs(d, exist_ok=True)
            for i, (text, delivery) in enumerate(cs["lines"]):
                if os.path.exists(f"{d}/{i}_{K - 1}.wav"):
                    continue
                instruct = f"{spec.W8_VOICES[v]['desc']} Delivery: {delivery}"
                torch.manual_seed(zlib.crc32(f"{v}/{c}/{i}/w13".encode()))
                t0 = time.time()
                wavs, sr = m.generate_voice_design(text=[text] * K, instruct=[instruct] * K, language="English",
                                                   max_new_tokens=int(cs["maxs"] * 1.6 * 12.5) + 10, **GEN)
                for k, w in enumerate(wavs):
                    sf.write(f"{d}/{i}_{k}.wav", np.asarray(w, dtype=np.float32), sr)
                n += K
                print(f"{v} {c} {i} {text!r} -> {[round(len(w) / sr, 2) for w in wavs]} {time.time() - t0:.1f}s", flush=True)
    print(f"HUMAN DONE {n} takes in {time.time() - t00:.0f}s", flush=True)


if __name__ == "__main__":
    {"refs": refs, "lines": lines, "human": human}[mode]()
