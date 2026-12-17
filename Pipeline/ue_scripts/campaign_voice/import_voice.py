"""W13 VOICE: import campaign_voice/final/<speaker>/*.wav -> /Game/BRCampaign/Voice/<speaker>/SW_* (sound class SC_BRCampaignVoice,
created here: no parent, so the UI's effects override of Master does not reach dialogue; UBRCampaignDialogue sets its volume from
FBRSettings::VoiceVolume), and campaign_voice/final_human/<voice>/<cat>/*.wav -> /Game/BRHuman/Voice/<voice>/<cat>/ (new human-voice
categories only). Incremental (content hash manifest). Removes stale SW_ assets in those folders. Headless: -run=pythonscript."""
import unreal, os, glob, json, hashlib
SRC = r"C:\Users\confido_employee\ue_scripts\campaign_voice\final"
SRC_H = r"C:\Users\confido_employee\ue_scripts\campaign_voice\final_human"
MAN = r"C:\Users\confido_employee\ue_scripts\campaign_voice\import_manifest.json"
ROOT = "/Game/BRCampaign/Voice"
HROOT = "/Game/BRHuman/Voice"
HCATS = ["comply", "panic_gun", "standoff", "hostile_shout"]
EAL = unreal.EditorAssetLibrary
man = json.load(open(MAN)) if os.path.exists(MAN) else {}

sc_path = ROOT + "/SC_BRCampaignVoice"
if not EAL.does_asset_exist(sc_path):
    sc = unreal.AssetToolsHelpers.get_asset_tools().create_asset("SC_BRCampaignVoice", ROOT, unreal.SoundClass, unreal.SoundClassFactory())
    EAL.save_loaded_asset(sc)
    print("VOICEIMP created", sc_path)
sc = unreal.load_asset(sc_path)

def sha(f):
    return hashlib.sha1(open(f, "rb").read()).hexdigest()

jobs = []   # (file, dest folder, name, campaign?)
for f in sorted(glob.glob(SRC + r"\*\*.wav")):
    jobs.append((f, ROOT + "/" + os.path.basename(os.path.dirname(f)), os.path.basename(f)[:-4], True))
for f in sorted(glob.glob(SRC_H + r"\*\*\*.wav")):
    cat = os.path.basename(os.path.dirname(f)); voice = os.path.basename(os.path.dirname(os.path.dirname(f)))
    jobs.append((f, f"{HROOT}/{voice}/{cat}", os.path.basename(f)[:-4], False))
want = set(); tasks = []; todo = []
for f, dest, n, camp in jobs:
    p = f"{dest}/{n}"
    want.add(p)
    h = sha(f)
    if man.get(p) == h and EAL.does_asset_exist(p):
        continue
    t = unreal.AssetImportTask()
    t.filename = f; t.destination_path = dest; t.destination_name = n
    t.replace_existing = True; t.automated = True; t.save = False
    tasks.append(t); todo.append((p, h, camp))
print("VOICEIMP importing", len(tasks), "of", len(jobs))
if tasks:
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks(tasks)
ok = 0
for p, h, camp in todo:
    a = unreal.load_asset(p)
    if a is None:
        print("VOICEIMP MISSING", p); continue
    try:
        a.set_editor_property("looping", False)
        a.set_editor_property("compression_quality", 80 if camp else 70)
        if camp:
            a.set_editor_property("sound_class_object", sc)
        if EAL.save_loaded_asset(a, only_if_is_dirty=False):
            man[p] = h; ok += 1
        else:
            print("VOICEIMP SAVEFAIL", p, "(file locked by a running game? retry later)")
    except Exception as e:
        print("VOICEIMP setprop", p, e)
stale = 0
folders = [ROOT] + [f"{HROOT}/{v}/{c}" for v in ["m01", "m02", "m03", "m04", "f01", "f02", "f03"] for c in HCATS]
for folder in folders:
    if not EAL.does_directory_exist(folder):
        continue
    for p in EAL.list_assets(folder, recursive=True, include_folder=False):
        q = p.split(".")[0]
        if os.path.basename(q).startswith("SW_") and q not in want:
            # delete_asset can report success in a commandlet and leave the file: count only what is gone from disk
            # (wave13/voice/stale_clean.sh removes leftovers; nothing references a stale wave)
            EAL.delete_asset(q)
            f = q.replace("/Game/", r"C:/Users/confido_employee/BallisticRangeUE/Content/") + ".uasset"
            if not os.path.exists(f):
                man.pop(q, None); stale += 1
            else:
                print("VOICEIMP DELETEFAIL", q, "(file still on disk; stale_clean.sh retries)")
json.dump(man, open(MAN, "w"), indent=0)
tot = 0.0
for p in want:
    a = unreal.load_asset(p) if EAL.does_asset_exist(p) else None
    if a: tot += a.get_editor_property("duration")
print(f"VOICEIMP DONE imported {ok}/{len(todo)}, assets {len(want)}, total {tot:.1f} s, stale_deleted={stale}")
