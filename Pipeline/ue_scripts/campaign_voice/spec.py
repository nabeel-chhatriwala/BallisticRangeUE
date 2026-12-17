"""W13 VOICE (2026-12-05): campaign voices and processing spec.

Every campaign character is DESIGNED from a text description (Qwen3-TTS 1.7B VoiceDesign): fictional people, nobody is cloned.
Consistency ("design, then clone"): for each character and delivery style we design N reference takes with VoiceDesign, pick
ONE (Whisper text match + WavLM speaker similarity), and then voice every line with the Qwen3-TTS 1.7B Base model in ICL clone
mode from that designed reference. The timbre therefore comes from one designed take, not from a fresh design per line.

Characters with a "voiceBase" (campaign.json) are played on that human variant's body: their design text is the wave-8 voice
description of the variant (ue_scripts/voice/voice_spec.py VOICES) and their reference is the candidate closest (WavLM-SV) to
the centroid of the variant's wave-8 verbal takes; the final waves are baked at the variant's in-game playback pitch
(Config/BRData/Human/voice.json "voices"), so dialogue and pain / fear sounds are the same person.
"""
import json, os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = "/mnt/c/Users/confido_employee/BallisticRangeUE"
CAMP = f"{PROJ}/Config/BRData/Campaign"
WORK = os.path.expanduser("~/.cache/ue_destruction/wave13/voice/work")
FINAL = f"{HERE}/final"                 # processed campaign waves (import source)
FINAL_HUMAN = f"{HERE}/final_human"     # new human-voice categories (import source)
W8_FINAL = "/mnt/c/Users/confido_employee/ue_scripts/voice/final"
OVERLAY = os.path.expanduser("~/.cache/ue_destruction/overlay/voice")
QWEN_VENV = os.path.expanduser("~/.cache/ue_destruction/wave13/voice/venv-qwentts/bin/python")
QA_VENV = os.path.expanduser("~/.cache/ue_destruction/wave8/voice/venv/bin/python")
DUB = os.path.expanduser("~/dubbing/models")
SR_OUT = 48000
DESIGN_VERSION = 1      # bump to regenerate every line

sys.path.insert(0, "/mnt/c/Users/confido_employee/ue_scripts/voice")
from voice_spec import VOICES as W8_VOICES   # noqa: E402

# ── characters ────────────────────────────────────────────────────────────────────────────────────────────────────────
# design text = who the voice is; styles = deliveries we keep a reference for (the line's style picks the reference)
_REF_TEXT = {
    "reyes": "Warden Actual to all posts. The package is moving in two minutes. Keep your sectors, keep your radios quiet, and tell me the moment anything looks wrong.",
    "mendel": "Alright, listen up. Front sight, smooth press, and you follow through. Speed comes later. Nobody ever won a fight by missing quickly.",
    "varga": "Thank you all for coming. I know it's cold, and I know some of you drove a long way. So let me tell you plainly why I'm here, and what I intend to do.",
    "okafor": "Range to the far plate is six hundred and twenty. Wind is light from the right, maybe two metres a second. Hold half a mil and send it when you're ready.",
    "hollis": "Warden Two, I'm at the east gate with the advance team. Vehicles are staged, the route's clear, and everybody's in position. We're good to go.",
    "morrow": "You have to understand something about this country. It doesn't run on speeches. It runs on people who are willing to make the hard decisions quietly.",
    "anchor": "Good evening, and welcome to Arland National News. Our top story tonight: the campaign enters its final month, and the Directorate is under scrutiny.",
    "cardinal": "Magpie to all teams. Hold your positions. We move on my mark, in two minutes. Radio silence until then. Acknowledge with clicks only.",
    "isd": "Directorate officers! Nobody move! Put your hands where we can see them, and step away from the vehicle, right now!",
    "player": "Protective Service! Drop the weapon! Drop it now! Show me your hands! Get down on the ground!",
}
_URGENT_REF = {
    "reyes": "Shots fired, shots fired! Cover and evacuate! Move the package now, go, go! All posts, hold your sectors!",
    "okafor": "Contact! Treeline, left side, two men with rifles! They're moving! Six, eyes left, now!",
    "hollis": "No, no, wait! Please, listen to me! It wasn't supposed to go like this, I swear! They said nobody would get hurt!",
    "varga": "Arland! Look at all of you! They said nobody would come out on a Tuesday, in the wind. Well, here you are!",
}

CHARACTERS = {
    "reyes": dict(design="A woman in her mid-forties with a low, calm, slightly husky voice and a neutral American accent; dry humour; "
                  "a seasoned federal agent.", calm="Clipped, professional radio delivery, calm and controlled, low and dry.",
                  urgent="Urgent and loud over the radio, commanding and fast, controlled adrenaline, not panicked."),
    "mendel": dict(design="A man in his early sixties with a gravelly, unhurried, deep voice, a slight smoker's rasp and a general American "
                   "accent; an old-school firearms range master, warm under the gruffness.", calm="Unhurried and gruff, dry, a little warm."),
    "varga": dict(base="f02", design=W8_VOICES["f02"]["desc"] + " She is a senator and former prosecutor: warm, wry and unafraid, a "
                  "little hoarse from weeks of campaigning.", calm="Confident and measured, warm, an orator's cadence, speaking clearly.",
                  urgent="Projecting to a large outdoor crowd from a podium, rousing and warm, an orator's rhythm, loud but not shouting."),
    "okafor": dict(design="A man in his early thirties with a soft-spoken, precise, calm voice, a warm mid-pitched tone and a light West "
                   "African lilt in his fluent English; quiet confidence, light humour.", calm="Calm, precise spotter's delivery, measured pace.",
                   urgent="Urgent but precise spotter's call over the radio, fast and clear, tense."),
    "hollis": dict(base="m04", design=W8_VOICES["m04"]["desc"] + " A deputy team leader, friendly and confident, a team guy.",
                   calm="Friendly, easy-going and confident over the radio.",
                   urgent="Cornered and panicked, desperate and brittle, voice cracking, breathing hard."),
    "morrow": dict(base="m03", design=W8_VOICES["m03"]["desc"] + " A senior security official: measured, paternal and cultured.",
                   calm="Soft, measured and quietly certain, never raising his voice, paternal."),
    "anchor": dict(design="A woman in her early thirties with a bright, light, clear, higher-pitched voice, crisp diction and a neutral "
                   "accent; a television news anchor (distinct from the low, husky detail leader).",
                   calm="Crisp, neutral broadcast news delivery, clear diction, steady pace."),
    "cardinal": dict(design="A man in his forties with a flat, cold, low voice and a neutral accent; a private military team leader.",
                     calm="Terse, flat, professional military radio voice, emotionless."),
    "isd": dict(base="m02", design=W8_VOICES["m02"]["desc"] + " A tactical police officer.",
                calm="Loud, authoritative police commands outdoors, tense but disciplined."),
    "player": dict(design="An adult federal agent in their early thirties with a firm, mid-low, androgynous voice and a neutral accent.",
                   calm="Loud, firm, controlled command voice shouted outdoors, authoritative, no panic."),
}
for _c, _d in CHARACTERS.items():
    _d["ref_text"] = _REF_TEXT[_c]
    if _c in _URGENT_REF:
        _d["urgent_text"] = _URGENT_REF[_c]

# per-line style overrides (default rule in style_for)
STYLE_OVERRIDE = {}


def style_for(lid, L):
    o = STYLE_OVERRIDE.get(lid)
    if o == "calm" or (o == "urgent" and "urgent" in CHARACTERS[L["speaker"]]):
        return o
    ch = CHARACTERS[L["speaker"]]
    if "urgent" not in ch:
        return "calm"
    if L["speaker"] == "varga":
        return "urgent" if L["channel"] == "world" else "calm"      # her rally speeches are projected
    if L["speaker"] == "hollis":
        return "urgent" if L["channel"] == "world" else "calm"      # m5: cornered
    return "urgent" if "!" in L["text"] else "calm"


# ── channel processing ───────────────────────────────────────────────────────────────────────────────────────────────
LUFS = dict(radio=-19.0, news=-20.0, briefing=-20.0, world=-17.0, player=-16.0)
RADIO = dict(lo=300.0, hi=3400.0, drive=2.2, comp_ratio=4.0, comp_thresh_db=-24.0, noise_db=-42.0, lead_s=0.11, tail_s=0.20)
ATT = {"world_default": "speech", "shout_speakers": {"varga", "isd"}}   # 3D attenuation profile of world lines


def att_for(L):
    if L["channel"] != "world":
        return "speech"
    if L["speaker"] in ATT["shout_speakers"] or "!" in L["text"]:
        return "shout"
    return "speech"


# ── dialogue data ────────────────────────────────────────────────────────────────────────────────────────────────────
def load_lines():
    """dialogue.json, then dialogue_*.json except dialogue_audio.json, in name order (a later id replaces an earlier one)."""
    files = [f"{CAMP}/dialogue.json"] + sorted(f"{CAMP}/{f}" for f in os.listdir(CAMP)
                                               if f.startswith("dialogue_") and f.endswith(".json") and f != "dialogue_audio.json")
    lines = {}
    for f in files:
        try:
            d = json.load(open(f))
        except Exception as e:
            print(f"WARNING cannot read {f}: {e}")
            continue
        for k, v in d.get("lines", {}).items():
            if k.startswith("_") or not isinstance(v, dict):
                continue
            lines[k] = dict(speaker=v.get("speaker", ""), text=v.get("text", ""), channel=v.get("channel", "radio"), file=os.path.basename(f))
    return lines


def characters():
    return json.load(open(f"{CAMP}/campaign.json"))["characters"]


def text_hash(speaker, text):
    """FNV-1a 32 of 'speaker|words' (words = lower-case a-z0-9 runs): MUST match BRDlgData::TextHash in BRCampaignDialogue.cpp."""
    norm = speaker.lower() + "|" + " ".join(re.findall(r"[a-z0-9]+", text.lower()))
    h = 2166136261
    for b in norm.encode("utf-8"):
        h ^= b
        h = (h * 16777619) & 0xFFFFFFFF
    return f"{h:08x}"


def voice_pitch(base):
    v = json.load(open(f"{PROJ}/Config/BRData/Human/voice.json"))
    return float(v.get("voices", {}).get(base, {}).get("pitch", 1.0))


# ── text normalisation for the Whisper match (digits -> words, UK/US spelling) ──────────────────────────────────────────
_ONES = "zero one two three four five six seven eight nine ten eleven twelve thirteen fourteen fifteen sixteen seventeen eighteen nineteen".split()
_TENS = "_ _ twenty thirty forty fifty sixty seventy eighty ninety".split()


def num_words(n):
    if n < 20: return _ONES[n]
    if n < 100: return _TENS[n // 10] + ("" if n % 10 == 0 else " " + _ONES[n % 10])
    if n < 1000: return _ONES[n // 100] + " hundred" + ("" if n % 100 == 0 else " " + num_words(n % 100))
    if n < 1000000: return num_words(n // 1000) + " thousand" + ("" if n % 1000 == 0 else " " + num_words(n % 1000))
    return str(n)


_SPELL = {"metres": "meters", "metre": "meter", "humour": "humor", "colours": "colors", "colour": "color", "centre": "center",
          "ok": "okay", "percent": "percent", "%": " percent", "mr": "mister", "o'clock": "oclock", "gonna": "going to",
          "alright": "all right", "favour": "favor", "defence": "defense", "realise": "realize", "organisation": "organization",
          "grey": "gray", "hundred": "", "and": ""}


def norm_words(s):
    s = s.lower().replace("-", " ").replace("%", " percent")
    s = re.sub(r"(\d),(\d)", r"\1\2", s)
    s = re.sub(r"(\d)\.(\d)", r"\1 point \2", s)   # "1.7" -> "one point seven"
    s = re.sub(r"\d+", lambda m: " " + num_words(int(m.group())) + " ", s)
    ws = re.sub(r"[^a-z' ]", " ", s).split()
    out = []
    for w in ws:
        w = w.strip("'")
        w = _SPELL.get(w, w)
        out += w.split()
    return [w for w in out if w]


def text_match(a, b):
    """max(word-level, letter-level) similarity after normalisation: the letter level forgives compounds and homophone splits
    Whisper cannot resolve ("treeline" / "tree line", "Shooter down" / "Shoot her down", "Arland" / "Our Land")."""
    import difflib
    wa, wb = norm_words(a), norm_words(b)
    r1 = difflib.SequenceMatcher(None, wa, wb, autojunk=False).ratio()
    r2 = difflib.SequenceMatcher(None, "".join(wa), "".join(wb), autojunk=False).ratio()
    return max(r1, r2)
