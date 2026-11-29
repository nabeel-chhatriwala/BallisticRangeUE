# LAKE: dump everything placed in the candidate lake region (actors + ISM/HISM instances) from Range_Main + sublevels.
# Output: C:/Users/confido_employee/ue_scripts/lake/out/region.json
import json, unreal, os
OUT = 'C:/Users/confido_employee/ue_scripts/lake/out'
os.makedirs(OUT, exist_ok=True)
X0, X1, Y0, Y1 = -5000.0, 50000.0, -30000.0, 30000.0   # cm
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
actors = eas.get_all_level_actors()
res = {'actors': [], 'inst': []}
for a in actors:
    try:
        lvl = a.get_outer().get_outer().get_name()
    except Exception:
        lvl = '?'
    cls = a.get_class().get_name()
    if 'Landscape' in cls:
        res['actors'].append({'lvl': lvl, 'label': a.get_actor_label(), 'cls': cls})
        continue
    isms = a.get_components_by_class(unreal.InstancedStaticMeshComponent)
    if isms:
        for c in isms:
            sm = c.get_editor_property('static_mesh')
            mn = sm.get_name() if sm else ''
            r = sm.get_bounds().sphere_radius if sm else 0
            n = c.get_instance_count()
            for i in range(n):
                t = c.get_instance_transform(i, True)
                p = t.translation
                if X0 <= p.x <= X1 and Y0 <= p.y <= Y1:
                    s = t.scale3d
                    res['inst'].append([lvl, a.get_actor_label(), c.get_name(), mn, i, p.x, p.y, p.z, max(s.x, s.y, s.z) * r])
        continue
    o, e = a.get_actor_bounds(False)
    if e.x > 1e5 or e.y > 1e5:
        res['actors'].append({'lvl': lvl, 'label': a.get_actor_label(), 'cls': cls, 'big': True})
        continue
    if X0 - e.x <= o.x <= X1 + e.x and Y0 - e.y <= o.y <= Y1 + e.y:
        res['actors'].append({'lvl': lvl, 'label': a.get_actor_label(), 'cls': cls, 'o': [o.x, o.y, o.z], 'e': [e.x, e.y, e.z],
                              'tags': [str(t) for t in a.tags]})
json.dump(res, open(OUT + '/region.json', 'w'))
unreal.log('LAKE dump: %d actors, %d instances' % (len(res['actors']), len(res['inst'])))
