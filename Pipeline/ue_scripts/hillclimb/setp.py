"""setp.py key.path=value ... : edit ue_scripts/polish/look_params.json (accepted hill-climb steps). Paths:
  PPV.film_toe=0.3   (PPV = PostProcess_Range.settings)   ACTOR.comp.prop=..  (literal group key, e.g. 'HeightFog.component.fog_density')
  tod.*.saturation=0.9 (all presets)   tod.Noon.saturation=0.9   tod.*mul.sky_light_intensity=1.2 (multiply all presets)
values are JSON."""
import json, sys, shutil, time
P = '/mnt/c/Users/confido_employee/ue_scripts/polish/look_params.json'
shutil.copy(P, '/home/confido_employee/.cache/ue_hc_grade/backup/look_params.%d.json' % time.time())
d = json.load(open(P))
for a in sys.argv[1:]:
    k, v = a.split('=', 1); v = json.loads(v)
    if k.startswith('tod.'):
        _, pn, f = k.split('.', 2)
        for p in d['_tod']['presets']:
            if pn in ('*', '*mul') or p['name'].replace(' ', '').lower() == pn.replace(' ', '').lower():
                if pn == '*mul':
                    p[f] = [x * v for x in p[f]] if isinstance(p[f], list) else round(p[f] * v, 6)
                else:
                    p[f] = v
        continue
    if k.startswith('PPV.'):
        g, f = 'PostProcess_Range.settings', k[4:]
    else:
        g, f = k.rsplit('.', 1)
    d.setdefault(g, {})[f] = v
json.dump(d, open(P, 'w'), indent=1)
print('look_params updated:', sys.argv[1:])
