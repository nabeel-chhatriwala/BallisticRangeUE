"""W13 VOICE: what needs voicing. Reads the merged dialogue (spec.load_lines) and writes WORK/plan.json:
id -> speaker, channel, style, text, tts_text, hash (generation key: speaker / words / style / design version; a change -> new takes),
thash (runtime text hash = BRDlgData::TextHash). Incremental: lines whose generation key did not change keep their picked take.
usage: python3 plan.py   (prints new / changed / unchanged / removed counts)"""
import hashlib, json, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import spec

# pronunciation helpers for the TTS only (the subtitle keeps the script text)
TTS_SUBST = [(r"\bmils\b", "mils"), (r"\bANN\b", "A N N")]


def tts_text(t):
    for a, b in TTS_SUBST:
        t = re.sub(a, b, t)
    return t


def main():
    lines = spec.load_lines()
    plan_f = f"{spec.WORK}/plan.json"
    old = json.load(open(plan_f)) if os.path.exists(plan_f) else {}
    plan, unknown = {}, []
    cf = f"{spec.WORK}/refs/chosen.json"
    chosen = json.load(open(cf)) if os.path.exists(cf) else {}
    for lid, L in sorted(lines.items()):
        if L["speaker"] not in spec.CHARACTERS:
            unknown.append((lid, L["speaker"]))
            continue
        st = spec.style_for(lid, L)
        tt = tts_text(L["text"])
        ref = os.path.basename(os.path.dirname(chosen.get(L["speaker"], {}).get(st, {}).get("src", ""))) + "/" + \
            os.path.basename(chosen.get(L["speaker"], {}).get(st, {}).get("src", "-"))
        key = f"{L['speaker']}|{' '.join(spec.norm_words(tt))}|{st}|{spec.DESIGN_VERSION}|{tt.count('!')}|{tt.count('?')}|{ref}"
        plan[lid] = dict(speaker=L["speaker"], channel=L["channel"], style=st, text=L["text"], tts_text=tt, file=L["file"],
                         hash=hashlib.sha1(key.encode()).hexdigest()[:12], thash=spec.text_hash(L["speaker"], L["text"]))
    os.makedirs(spec.WORK, exist_ok=True)
    json.dump(plan, open(plan_f, "w"), indent=1)
    new = [l for l in plan if l not in old]
    chg = [l for l in plan if l in old and old[l]["hash"] != plan[l]["hash"]]
    rem = [l for l in old if l not in plan]
    print(f"PLAN {len(plan)} lines: {len(new)} new, {len(chg)} changed, {len(plan) - len(new) - len(chg)} unchanged, {len(rem)} removed"
          f"{'; UNKNOWN SPEAKERS ' + str(unknown) if unknown else ''}")
    if chg: print("  changed:", chg[:20])
    if new and old: print("  new:", new[:30])


if __name__ == "__main__":
    main()
