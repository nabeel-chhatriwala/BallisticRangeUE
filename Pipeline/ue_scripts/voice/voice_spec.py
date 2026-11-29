"""W8 VOICE (2026-11-28): voices + line set for the human targets. Every voice is DESIGNED from a text description
(Qwen3-TTS 1.7B VoiceDesign): fictional people, nobody is cloned. One voice per variant of
Config/BRData/Human/variants.json (m01..m04, f01..f03; the 'h' LOOK variants share the voice of their base id).

CATS[cat] = dict(lines=[(text, delivery)], k=candidates per line, keep=takes kept per line, maxs=max seconds,
                 verbal=bool, kind=filter profile used by qa.py)
"""

VOICES = {
    "m01": dict(sex="m", age=25, desc="A young man in his mid-twenties with a light, slightly nasal tenor voice and a general American "
                "accent; he talks quickly and a little breathily."),
    "m02": dict(sex="m", age=46, desc="A big, heavyset man in his mid-forties with a deep, resonant, chesty bass-baritone voice, slightly "
                "raspy, with a warm Southern American accent."),
    "m03": dict(sex="m", age=58, desc="A man in his late fifties with a soft, slightly hoarse, mid-pitched older voice and a light Mandarin "
                "Chinese accent in his fluent English."),
    "m04": dict(sex="m", age=35, desc="A fit, strong man in his mid-thirties with a firm, clear, mid-low baritone voice and a slight "
                "Hispanic American accent."),
    "f01": dict(sex="f", age=31, desc="A woman in her early thirties with a warm, full, slightly low alto voice and a general American "
                "accent."),
    "f02": dict(sex="f", age=55, desc="A woman in her mid-fifties with a mature, slightly husky, smoky voice and a northern English "
                "accent."),
    "f03": dict(sex="f", age=24, desc="A young woman in her mid-twenties with a bright, clear, higher-pitched voice and a neutral "
                "American accent; crisp and quick."),
}

# deliveries: realistic, frightened civilians; never comedic, no taunting
_SHOUT_SCARED = "Suddenly frightened and startled, loud and sharp, voice tight with fear, real and unacted."
_COMPLY = "Terrified but trying to comply, breathless and shaky, talking fast, voice trembling, real fear."
_BEG = "Desperately begging for their life, voice cracking and shaking, on the verge of tears, raw and real."
_FLEE = "Panicked, shouting while running away, out of breath, voice high and strained with terror."
_WEAK = "Badly hurt and weak, voice hoarse and strained with pain, gasping between words, quiet and fading."

CATS = {
    "alarm": dict(verbal=True, k=4, keep=1, maxs=2.6, kind="speech", lines=[
        ("Whoa, whoa!", _SHOUT_SCARED),
        ("Hey! Put that down!", _SHOUT_SCARED),
        ("Hey, hey! What are you doing?", _SHOUT_SCARED),
        ("Whoa! Easy, easy!", _SHOUT_SCARED),
        ("What the hell?!", "Shocked and alarmed, loud, voice jumping up in pitch."),
    ]),
    "surrender": dict(verbal=True, k=4, keep=1, maxs=4.0, kind="speech", lines=[
        ("Okay, okay! I'm not doing anything!", _COMPLY),
        ("Alright! My hands are up, see? My hands are up!", _COMPLY),
        ("I'm not armed! I'm not armed!", _COMPLY),
        ("Okay... okay. Just take it easy.", "Very scared, trying to stay calm, quiet and shaky, slow breaths between words."),
        ("I'm getting down, I'm getting down!", _COMPLY),
    ]),
    "plead": dict(verbal=True, k=4, keep=1, maxs=4.0, kind="speech", lines=[
        ("Don't shoot! Please!", _BEG),
        ("Please, I don't want to die.", "Sobbing and begging, voice breaking, quiet and desperate."),
        ("Please, please don't. I have a family.", _BEG),
        ("Please... just let me go. I won't tell anyone.", _BEG),
        ("No, no, no, please!", "Terrified, begging, rising panic, voice cracking."),
    ]),
    "panic": dict(verbal=True, k=4, keep=1, maxs=3.0, kind="speech", lines=[
        ("Help! Somebody help!", _FLEE),
        ("Oh God! Oh God!", _FLEE),
        ("He's got a gun! Run!", _FLEE),
        ("Somebody call the police!", _FLEE),
    ]),
    "call_help": dict(verbal=True, k=4, keep=1, maxs=4.5, kind="speech", lines=[
        ("Somebody... help me...", _WEAK),
        ("I've been shot... help...", _WEAK),
        ("Please... call an ambulance...", _WEAK),
        ("Oh God... I'm bleeding...", _WEAK),
    ]),
    "whimper": dict(verbal=True, k=4, keep=1, maxs=3.5, kind="speech_soft", lines=[
        ("No... no... no...", "Whimpering quietly in terror, crying, breathy and trembling, barely voiced."),
        ("Oh God... oh God... please...", "Whispering and sobbing, terrified, shaky breaths."),
        ("Please... please...", "Crying softly, whimpering, curled up in fear."),
    ]),
    # ── non-verbal ──
    "pain_light": dict(verbal=False, k=6, keep=2, maxs=1.0, kind="grunt", lines=[
        ("Ugh!", "A short, sharp, involuntary grunt of sudden pain, like being hit hard, not a word."),
        ("Agh!", "A short, sharp cry of sudden pain, caught off guard, not a word."),
        ("Hnngh!", "A tight, strained grunt through clenched teeth, sudden pain."),
        ("Ah!", "A sharp gasp of shock and pain, very short."),
        ("Hhuh!", "A sudden sharp intake of breath from shock and pain, almost no voice."),
    ]),
    "pain_severe": dict(verbal=False, k=6, keep=2, maxs=2.6, kind="cry", lines=[
        ("Aagh! Aaagh!", "Crying out in severe pain, raw and loud, real agony, not words."),
        ("Ahh! Oh God, it hurts!", "Crying out in severe pain, voice breaking, desperate."),
        ("Aaaah!", "A loud, raw cry of severe pain."),
        ("Nnnngh... aagh!", "Groaning through clenched teeth then crying out in agony."),
    ]),
    "scream": dict(verbal=False, k=6, keep=2, maxs=3.2, kind="scream", lines=[
        ("Aaaaaaah!", "A long, loud, terrified scream of pain and fear at the top of the lungs, raw and real."),
        ("Aaaaagh!", "A loud scream of agony, raw, cracking at the end."),
    ]),
    "breath_heavy": dict(verbal=False, k=6, keep=2, maxs=5.0, kind="breath", lines=[
        ("Hah... hah... hah... hah... hah...", "Heavy, fast breathing after sprinting in fear, out of breath, mouth open, no voice, only breath."),
        ("Hhh... hhh... hhh... hhh...", "Frightened, rapid, shaky breathing, no words, no voice, only air."),
    ]),
    "breath_labored": dict(verbal=False, k=6, keep=2, maxs=5.0, kind="breath", lines=[
        ("Hhhh... hhh... hhhh...", "Slow, labored, strained breathing of a badly injured person, weak and shallow, no voice."),
        ("Hhh... uhh... hhh...", "Weak, ragged breathing with a faint groan on the out-breath, hurt and exhausted."),
    ]),
    "cough_wet": dict(verbal=False, k=6, keep=2, maxs=2.5, kind="cough", lines=[
        ("Khh! Khh-hh!", "Coughing wetly and weakly, choking on fluid in the throat, badly hurt."),
        ("Hkh... khh!", "A weak, wet, gurgling cough of an injured person."),
    ]),
    "dying": dict(verbal=False, k=6, keep=2, maxs=3.5, kind="moan", lines=[
        ("Ohhh...", "A very weak, faint, breathy moan of a badly wounded person, fading, barely conscious."),
        ("Nnnh...", "A faint, weak groan, barely audible, exhausted and fading."),
        ("Uhhh...", "A weak, low, breathy moan of pain, almost silent."),
        ("Mmm... nnh...", "Faint, drowsy moaning, fading away."),
    ]),
    "agonal": dict(verbal=False, k=6, keep=2, maxs=2.0, kind="gasp", lines=[
        ("Hhk.", "A single weak, involuntary, gasping breath, a snoring catch in the throat, unconscious."),
        ("Hhhhk... hh.", "A slow, deep, irregular gasping breath of an unconscious person, raspy throat."),
    ]),
}

# breath_wet is DERIVED (qa.py): breath_labored takes + a wet rattle / gurgle layer (lung wound, hemothorax).
DERIVED = {"breath_wet": ["breath_labored", "breath_heavy"]}   # lung wound: labored or rapid shallow breathing + rattle

# jaw scale written into the loudness envelope (FACE opens the mouth by it): quiet categories open less
JAW = dict(alarm=1.0, surrender=0.9, plead=0.95, panic=1.0, call_help=0.6, whimper=0.5, pain_light=0.7, pain_severe=1.0, scream=1.0,
           breath_heavy=0.45, breath_labored=0.35, breath_wet=0.35, cough_wet=0.6, dying=0.4, agonal=0.45)

# target loudness per category (LUFS-ish, integrated over the trimmed take): the RELATIVE levels between categories are the
# point (a scream is ~20 dB above a weak moan); UE attenuation adds distance on top
LUFS = dict(alarm=-16, surrender=-19, plead=-18, panic=-15, call_help=-25, whimper=-28, pain_light=-19, pain_severe=-15, scream=-12,
            breath_heavy=-27, breath_labored=-31, breath_wet=-30, cough_wet=-24, dying=-31, agonal=-30)
