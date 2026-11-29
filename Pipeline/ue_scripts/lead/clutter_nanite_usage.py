# LEAD: clutter instances (Nanite HISM) render the default material in -game because the ROOT materials of
# /Game/Range/Clutter/MI/* lack the "Used with Nanite" usage flag. Mode from clutter_nanite_usage.mode ("list" | "apply").
import os
import unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
here = os.path.dirname(os.path.abspath(__file__))
mode = open(os.path.join(here, 'clutter_nanite_usage.mode')).read().strip()
roots = {}
for p in eal.list_assets('/Game/Range/Clutter/MI', recursive=True, include_folder=False):
    a = eal.load_asset(p)
    if isinstance(a, unreal.MaterialInterface):
        b = a.get_base_material()
        if b:
            roots[b.get_path_name()] = b
changed = []
for path, m in sorted(roots.items()):
    was = bool(m.get_editor_property('used_with_nanite'))
    L('NANITEFIX root %s used_with_nanite=%s' % (path, was))
    if was or mode != 'apply':
        continue
    if not path.startswith('/Game/'):
        L('NANITEFIX skip (not project content) %s' % path)
        continue
    m.set_editor_property('used_with_nanite', True)
    unreal.MaterialEditingLibrary.recompile_material(m)
    if eal.save_loaded_asset(m, False):
        changed.append(path)
    else:
        L('NANITEFIX SAVE FAILED %s' % path)
L('NANITEFIX mode=%s roots=%d changed=%d' % (mode, len(roots), len(changed)))
