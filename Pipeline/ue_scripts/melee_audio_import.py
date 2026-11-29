import unreal, os, glob
src = r'C:\Users\confido_employee\ue_scripts\melee_audio'
tasks = []
for f in sorted(glob.glob(src + r'\*.wav')):
    n = os.path.basename(f)[:-4]
    t = unreal.AssetImportTask()
    t.filename = f; t.destination_path = '/Game/Melee/Audio'; t.destination_name = n
    t.replace_existing = True; t.automated = True; t.save = True
    tasks.append(t)
unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks(tasks)
ok = 0
for t in tasks:
    n = t.destination_name
    a = unreal.load_asset('/Game/Melee/Audio/' + n)
    if a is None: print('KAT MISSING', n); continue
    try:
        a.set_editor_property('looping', False); a.set_editor_property('volume', 1.0)
        short = a.get_editor_property('duration') < 0.3
        a.set_editor_property('compression_quality', 60)
        unreal.EditorAssetLibrary.save_loaded_asset(a)
    except Exception as e: print('KAT setprop', n, e)
    print('KAT', n, round(a.get_editor_property('duration'), 3), a.get_editor_property('num_channels'), a.get_editor_property('looping'), a.get_editor_property('volume'))
    ok += 1
print('KAT DONE', ok, len(tasks))
