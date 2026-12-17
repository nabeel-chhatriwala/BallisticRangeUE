"""W13 VOICE (2026-12-05): NEW human-voice categories for the 7 wave-8 voices (m01..m04, f01..f03), same format and pipeline
as ue_scripts/voice/voice_spec.py CATS (VoiceDesign from the voice's wave-8 description + a delivery; picked by Whisper text match
and WavLM similarity to the centroid of that voice's existing wave-8 verbal takes, so they sound like the same person).
HOSTILE triggers them through UBRVoiceComponent::Say(<category>). Never taunts or slurs."""

_COMPLY_ARMED = ("Scared and complying with armed police, loud and fast, breathless, voice shaking, putting a weapon down, "
                 "real fear, unacted.")
_SEE_GUN = "Suddenly terrified, shouting a warning to the people around, loud, high and strained, real panic, unacted."
_STANDOFF = ("Nervous and jumpy, defensive, talking fast and loud, voice tight with tension, trying to talk their way out, "
             "not threatening, unacted.")
_TACTICAL = "A short, loud, sharp tactical shout to teammates outdoors, focused and urgent, clipped, not scared, unacted."

HUMAN_CATS = {
    "comply": dict(verbal=True, k=6, keep=1, maxs=3.4, kind="speech", lines=[
        ("Okay! Okay! It's down!", _COMPLY_ARMED),
        ("Don't shoot, I'm putting it down!", _COMPLY_ARMED),
        ("Alright, alright! I'm dropping it!", _COMPLY_ARMED),
        ("It's on the ground! It's on the ground!", _COMPLY_ARMED),
        ("Okay... I'm done. I'm done.", "Defeated and out of breath, giving up, shaky and quieter, real fear."),
    ]),
    "panic_gun": dict(verbal=True, k=6, keep=1, maxs=3.0, kind="speech", lines=[
        ("Gun! He's got a gun!", _SEE_GUN),
        ("Oh my God, he's got a gun!", _SEE_GUN),
        ("Get down! Everybody get down!", _SEE_GUN),
        ("Gun! Run!", _SEE_GUN),
    ]),
    "standoff": dict(verbal=True, k=6, keep=1, maxs=3.4, kind="speech", lines=[
        ("Whoa, whoa, it's not what you think!", _STANDOFF),
        ("Hey, back off! Just back off, okay?", _STANDOFF),
        ("I'm not doing anything! Just stay back!", _STANDOFF),
        ("Easy! Easy! Nobody has to get hurt!", _STANDOFF),
    ]),
    "hostile_shout": dict(verbal=True, k=6, keep=1, maxs=1.8, kind="speech", lines=[
        ("Move!", _TACTICAL),
        ("Go, go, go!", _TACTICAL),
        ("Contact!", _TACTICAL),
        ("Moving!", _TACTICAL),
        ("Cover me!", _TACTICAL),
        ("Push up!", _TACTICAL),
    ]),
}

JAW = dict(comply=1.0, panic_gun=1.0, standoff=0.95, hostile_shout=1.0)
LUFS = dict(comply=-16, panic_gun=-14, standoff=-16, hostile_shout=-14)
# voice.json "categories" entries (priority / cool-down / attenuation / consciousness gate)
CAT_CFG = {
    "comply":        {"priority": 0.65, "cooldownS": 2.5, "attenuation": "shout", "states": ["alert", "impaired"]},
    "panic_gun":     {"priority": 0.65, "cooldownS": 3.0, "attenuation": "shout", "states": ["alert"]},
    "standoff":      {"priority": 0.6,  "cooldownS": 3.0, "attenuation": "shout", "states": ["alert", "impaired"]},
    "hostile_shout": {"priority": 0.55, "cooldownS": 2.0, "attenuation": "shout", "states": ["alert"]},
}
