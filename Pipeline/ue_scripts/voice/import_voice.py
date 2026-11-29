"""W8 VOICE: import ue_scripts/voice/final/<voice>/<cat>/*.wav -> /Game/BRHuman/Voice/<voice>/<cat>/SW_*.
Removes stale SW_ assets under /Game/BRHuman/Voice that have no WAV any more. Run headless (-run=pythonscript) on the voice shadow."""
import unreal, os, glob
SRC = r"C:\Users\confido_employee\ue_scripts\voice\final"
ROOT = "/Game/BRHuman/Voice"
tasks, want = [], set()
for f in sorted(glob.glob(SRC + r"\*\*\*.wav")):
    cat = os.path.basename(os.path.dirname(f)); voice = os.path.basename(os.path.dirname(os.path.dirname(f)))
    n = os.path.basename(f)[:-4]
    dest = f"{ROOT}/{voice}/{cat}"
    want.add(f"{dest}/{n}")
    t = unreal.AssetImportTask()
    t.filename = f; t.destination_path = dest; t.destination_name = n
    t.replace_existing = True; t.automated = True; t.save = False
    tasks.append(t)
print("VOICEIMP importing", len(tasks))
unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks(tasks)
ok, tot_dur = 0, 0.0
for p in sorted(want):
    a = unreal.load_asset(p)
    if a is None:
        print("VOICEIMP MISSING", p); continue
    try:
        a.set_editor_property("looping", False)
        a.set_editor_property("compression_quality", 70)
        unreal.EditorAssetLibrary.save_loaded_asset(a, only_if_is_dirty=False)
    except Exception as e:
        print("VOICEIMP setprop", p, e)
    tot_dur += a.get_editor_property("duration"); ok += 1
stale = 0
for p in unreal.EditorAssetLibrary.list_assets(ROOT, recursive=True, include_folder=False):
    q = p.split(".")[0]
    if q not in want and os.path.basename(q).startswith("SW_"):
        unreal.EditorAssetLibrary.delete_asset(q); stale += 1
print(f"VOICEIMP DONE ok={ok}/{len(want)} total {tot_dur:.1f} s stale_deleted={stale}")
