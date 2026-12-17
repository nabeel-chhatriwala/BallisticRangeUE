# W12 SWEEP copy of LEAD usage_fix.py (ue_scripts/lead) for the ejected-case materials of the ar15 / m700 / m82 (same method as the 9x19 fix of 11-26).
# LEAD: materials that render the DEFAULT material in -game ("missing usage flag Nanite / InstancedStaticMeshes! Default
# Material will be used in game" - -game cannot set usage flags at runtime like the editor does). Pre-existing content
# issue found in the user's own play.log. Mode file usage_fix.mode: "list" (report + write usage_fix_plan.json) | "apply".
# Project base materials get the flags set; MIs whose base is ENGINE content (/InterchangeAssets/...) are re-parented to
# a project copy of that engine material (same graph / parameters) that carries the flags.
import os, json
import unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
here = os.path.dirname(os.path.abspath(__file__))
mode = open(os.path.join(here, 'usage_fix.mode')).read().strip()
items = json.load(open(os.path.join(here, 'usage_fix_list.json')))
FLAG = {'Nanite': 'used_with_nanite', 'InstancedStaticMeshes': 'used_with_instanced_static_meshes'}
COPY_DIR = '/Game/Range/Materials/EngineCopies'
base_flags, reparent = {}, {}
for it in items:
    m = unreal.load_asset(it['mat'])
    if m is None:
        L('USAGEFIX missing asset %s' % it['mat']); continue
    base = m.get_base_material()
    bp = base.get_path_name()
    base_flags.setdefault(bp, set()).update(FLAG[f] for f in it['flags'] if f in FLAG)
    if not bp.startswith('/Game/'):
        cur = m   # the topmost project MI whose parent is outside the project
        while isinstance(cur, unreal.MaterialInstance):
            par = cur.get_editor_property('parent')
            if par is None or not par.get_path_name().startswith('/Game/'):
                break
            cur = par
        if isinstance(cur, unreal.MaterialInstance) and cur.get_path_name().startswith('/Game/'):
            reparent[cur.get_path_name()] = bp
        else:
            L('USAGEFIX cannot fix %s (no project MI above engine base %s)' % (it['mat'], bp))
plan = {'project_bases': {}, 'engine_bases': {}, 'reparent': reparent}
for bp, fl in sorted(base_flags.items()):
    b = unreal.load_asset(bp)
    need = sorted(f for f in fl if not b.get_editor_property(f))
    (plan['project_bases'] if bp.startswith('/Game/') else plan['engine_bases'])[bp] = need
json.dump(plan, open(os.path.join(here, 'usage_fix_plan.json'), 'w'), indent=1)
L('USAGEFIX plan: %d project bases, %d engine bases, %d MIs to re-parent' % (len(plan['project_bases']), len(plan['engine_bases']), len(reparent)))
if mode == 'apply':
    saved, failed = 0, []
    for bp, need in plan['project_bases'].items():
        if not need: continue
        b = unreal.load_asset(bp)
        for f in need: b.set_editor_property(f, True)
        MEL.recompile_material(b)
        if eal.save_loaded_asset(b, False): saved += 1
        else: failed.append(bp)
    copies = {}
    for bp, need in plan['engine_bases'].items():
        name = bp.split('.')[-1]
        dst = '%s/%s_Project' % (COPY_DIR, name)
        if not eal.does_asset_exist(dst):
            eal.duplicate_asset(bp.split('.')[0], dst)
        c = unreal.load_asset(dst)
        miss = [f for f in set(base_flags[bp]) if not c.get_editor_property(f)]   # W12 SWEEP: do not re-save a copy that already has the flags
        if miss:
            for f in miss: c.set_editor_property(f, True)
            MEL.recompile_material(c)
            if eal.save_loaded_asset(c, False): saved += 1
            else: failed.append(dst)
        else:
            L('USAGEFIX copy %s already has %s (not re-saved)' % (dst, sorted(base_flags[bp])))
        copies[bp] = c
    for mi_path, bp in reparent.items():
        mi = unreal.load_asset(mi_path)
        MEL.set_material_instance_parent(mi, copies[bp])
        L('USAGEFIX re-parented %s -> %s' % (mi_path, copies[bp].get_path_name()))
        if eal.save_loaded_asset(mi, False): saved += 1
        else: failed.append(mi_path)
    L('USAGEFIX applied: saved %d, failed %d %s' % (saved, len(failed), failed[:10]))
