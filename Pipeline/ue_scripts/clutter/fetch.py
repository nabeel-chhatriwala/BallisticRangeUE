#!/usr/bin/env python3
"""CC0 fetcher for CLUTTER (hill-climb). Each asset goes into its own new dir under C:/Users/confido_employee/ue_assets_clutter/dl/<id>/.
  fetch.py ph <id> <res> [maps...]     Poly Haven texture set (jpg preferred, png for Displacement)
  fetch.py acg <id> <res>              ambientCG <id>_<res>-JPG.zip (extracted)
  fetch.py phmodel <id> <res>          Poly Haven gltf model + textures
Every asset used is appended to C:/Users/confido_employee/ue_assets_clutter/CREDITS.md"""
import sys, os, json, urllib.request, zipfile, io
UA = {'User-Agent': 'asset-fetch/1.0'}
ROOT = '/mnt/c/Users/confido_employee/ue_assets_clutter/dl'
CRED = '/mnt/c/Users/confido_employee/ue_assets_clutter/CREDITS.md'
def get(url):
    return urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=600).read()
def dl(url, path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if os.path.exists(path) and os.path.getsize(path) > 0: print('have', path); return
    b = get(url); open(path + '.part', 'wb').write(b); os.replace(path + '.part', path); print('got ', path, len(b) // 1024, 'KB')
def credit(line):
    have = open(CRED).read() if os.path.exists(CRED) else '# CLUTTER (hill-climb) CC0 asset credits\n'
    if line not in have:
        open(CRED, 'w').write(have + line + '\n')
cmd, aid, res = sys.argv[1:4]
out = os.path.join(ROOT, aid)
if cmd == 'ph':
    maps = sys.argv[4:] or ['Diffuse', 'nor_gl', 'Rough', 'AO', 'Displacement']
    f = json.loads(get(f'https://api.polyhaven.com/files/{aid}'))
    for m in maps:
        if m not in f: print('no map', m); continue
        r = f[m].get(res) or f[m][sorted(f[m])[-1]]
        pref = ['png', 'exr'] if m == 'Displacement' else ['jpg', 'png']
        fmt = next((p for p in pref if p in r), sorted(r)[0])
        dl(r[fmt]['url'], os.path.join(out, f'{aid}_{m}_{res}.{fmt}'))
    credit(f'- Poly Haven texture `{aid}` ({res}) CC0 https://polyhaven.com/a/{aid}')
elif cmd == 'acg':
    os.makedirs(out, exist_ok=True)
    z = get(f'https://ambientcg.com/get?file={aid}_{res}-JPG.zip')
    with zipfile.ZipFile(io.BytesIO(z)) as zf:
        for n in zf.namelist():
            if '/' in n or '..' in n: continue
            if n.lower().endswith(('.jpg', '.png')):
                open(os.path.join(out, n), 'wb').write(zf.read(n)); print('got ', n)
    credit(f'- ambientCG `{aid}` ({res}-JPG) CC0 https://ambientcg.com/view?id={aid}')
elif cmd == 'phmodel':
    f = json.loads(get(f'https://api.polyhaven.com/files/{aid}'))['gltf'][res]['gltf']
    dl(f['url'], os.path.join(out, f'{aid}.gltf'))
    for rel, inc in f.get('include', {}).items():
        if '..' in rel: continue
        dl(inc['url'], os.path.join(out, rel))
    credit(f'- Poly Haven model `{aid}` ({res}) CC0 https://polyhaven.com/a/{aid}')
if cmd == 'phmodeltex':
    f = json.loads(get(f'https://api.polyhaven.com/files/{aid}'))['gltf']
    r = res if res in f else sorted(f)[-1]
    for rel, inc in f[r]['gltf'].get('include', {}).items():
        if not rel.startswith('textures/') or '..' in rel: continue
        dl(inc['url'], os.path.join(out, os.path.basename(rel)))
    credit(f'- Poly Haven model textures `{aid}` ({r}) CC0 https://polyhaven.com/a/{aid}')
