# LAKE: apply out/veg_plan.json (veg_plan.py) to the instanced meshes of the range sublevels and save the changed levels.
# Shadow project only:  lk.sh py veg_apply.py
import unreal, json
OUT = 'C:/Users/confido_employee/ue_scripts/lake/out'
plan = json.load(open(OUT + '/veg_plan.json'))
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
by_label = {}
for a in eas.get_all_level_actors():
    try:
        lvl = a.get_outer().get_outer().get_name()
    except Exception:
        continue
    by_label[(lvl, a.get_actor_label())] = a
changed = set()
for lvl, entries in plan.items():
    for lab, comp, rem, shift in entries:
        a = by_label.get((lvl, lab))
        if not a:
            unreal.log_warning('LAKE veg: actor %s/%s missing' % (lvl, lab)); continue
        c = [x for x in a.get_components_by_class(unreal.InstancedStaticMeshComponent) if x.get_name() == comp]
        if not c:
            unreal.log_warning('LAKE veg: comp %s/%s/%s missing' % (lvl, lab, comp)); continue
        c = c[0]
        n0 = c.get_instance_count()
        for idx, dzcm in shift:
            t = c.get_instance_transform(idx, True)
            t.translation = unreal.Vector(t.translation.x, t.translation.y, t.translation.z + dzcm)
            c.update_instance_transform(idx, t, True, True, True)
        nr = unreal.BRLakeEditorLibrary.remove_instances(c, rem) if rem else 0
        unreal.log('LAKE veg %s/%s/%s: %d -> %d (removed %d, shifted %d)' % (lvl, lab, comp, n0, c.get_instance_count(), nr, len(shift)))
        a.modify()
        changed.add(lvl)
dirty = unreal.EditorLoadingAndSavingUtils.get_dirty_map_packages()
unreal.log('LAKE veg dirty maps: %s' % [p.get_name() for p in dirty])
to_save = [p for p in dirty if p.get_name().split('/')[-1] in changed]
unreal.log('LAKE veg saving %s -> %s' % ([p.get_name() for p in to_save], unreal.EditorLoadingAndSavingUtils.save_packages(to_save, True)))
