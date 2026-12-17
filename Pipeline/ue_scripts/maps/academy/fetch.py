#!/usr/bin/env python3
"""W14 ACADEMY CC0 fetcher (copy of KIT fetch.py). Each asset goes into its own new directory under C:/Users/confido_employee/ue_assets_w14/kit/<kind>/<id>/.
  fetch.py phtex <id> [res]          Poly Haven texture set (Diffuse jpg, nor_dx jpg/png, arm jpg/png, Rough, AO)
  fetch.py acg <id> [res]            ambientCG <id>_<res>-JPG.zip (extracted, flat files only)
  fetch.py phmodel <id> [res]        Poly Haven glTF model + textures
  fetch.py bk <assetBaseId>          BlenderKit FREE asset (CC0 / royalty-free) glb -> bk/<id>/model.glb (+ meta.json)
Every asset is recorded in ~/.cache/ue_destruction/wave14/assets/LICENSES.md (source URL, licence, author)."""
import io, json, os, sys, urllib.request, uuid, zipfile
UA = {"User-Agent": "BR-academy-fetch/1.0"}
ROOT = "/mnt/c/Users/confido_employee/ue_assets_w14/academy"
LIC = os.path.expanduser("~/.cache/ue_destruction/wave14/assets/LICENSES.md")


def get(url, hdr=None):
    h = dict(UA); h.update(hdr or {})
    return urllib.request.urlopen(urllib.request.Request(url, headers=h), timeout=900).read()


def dl(url, path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if os.path.exists(path) and os.path.getsize(path) > 0:
        return
    b = get(url)
    open(path + ".part", "wb").write(b); os.replace(path + ".part", path)
    print("got", path, len(b) // 1024, "KB")


def record(line):
    os.makedirs(os.path.dirname(LIC), exist_ok=True)
    have = open(LIC).read() if os.path.exists(LIC) else (
        "# W14 asset licences (all areas append here)\n\n| area | asset | source | licence | author | notes |\n|---|---|---|---|---|---|\n")
    if line not in have:
        open(LIC, "w").write(have + line + "\n")


def safe_join(base, rel):
    p = os.path.normpath(os.path.join(base, rel))
    assert p.startswith(os.path.normpath(base) + os.sep), rel
    return p


def phtex(aid, res="2k"):
    out = os.path.join(ROOT, "tex", aid)
    f = json.loads(get("https://api.polyhaven.com/files/%s" % aid))
    want = [("Diffuse", ["jpg", "png"]), ("nor_dx", ["jpg", "png"]), ("arm", ["jpg", "png"]), ("Rough", ["jpg", "png"]),
            ("AO", ["jpg", "png"])]
    for m, pref in want:
        if m not in f:
            continue
        r = f[m].get(res) or f[m][sorted(f[m])[-1]]
        fmt = next((p for p in pref if p in r), sorted(r)[0])
        dl(r[fmt]["url"], os.path.join(out, "%s_%s_%s.%s" % (aid, m, res, fmt)))
    record("| ACADEMY | texture `%s` (%s) | https://polyhaven.com/a/%s | CC0 | Poly Haven | |" % (aid, res, aid))


def acg(aid, res="2K"):
    out = os.path.join(ROOT, "tex", aid)
    os.makedirs(out, exist_ok=True)
    if any(n.endswith(".jpg") for n in os.listdir(out)):
        return
    z = get("https://ambientcg.com/get?file=%s_%s-JPG.zip" % (aid, res))
    with zipfile.ZipFile(io.BytesIO(z)) as zf:
        for n in zf.namelist():
            if "/" in n or "\\" in n or ".." in n:
                continue
            if n.lower().endswith((".jpg", ".png")):
                open(os.path.join(out, n), "wb").write(zf.read(n)); print("got", n)
    record("| ACADEMY | material `%s` (%s-JPG) | https://ambientcg.com/view?id=%s | CC0 | ambientCG | |" % (aid, res, aid))


def phmodel(aid, res="2k"):
    out = os.path.join(ROOT, "models", aid)
    f = json.loads(get("https://api.polyhaven.com/files/%s" % aid))["gltf"]
    r = res if res in f else sorted(f)[-1]
    e = f[r]["gltf"]
    dl(e["url"], os.path.join(out, "%s.gltf" % aid))
    for rel, inc in e.get("include", {}).items():
        dl(inc["url"], safe_join(out, rel))
    record("| ACADEMY | model `%s` (%s glTF) | https://polyhaven.com/a/%s | CC0 | Poly Haven | |" % (aid, r, aid))


def bk(base_id):
    out = os.path.join(ROOT, "bk", base_id)
    os.makedirs(out, exist_ok=True)
    r = json.loads(get("https://www.blenderkit.com/api/v1/search/?query=asset_base_id:%s" % base_id))["results"][0]
    lic = r.get("license")
    assert r.get("isFree") and lic in ("cc_zero", "royalty_free"), (base_id, r.get("isFree"), lic)
    json.dump({k: r.get(k) for k in ("name", "license", "assetBaseId", "description", "tags")} |
              {"author": (r.get("author") or {}).get("fullName")}, open(os.path.join(out, "meta.json"), "w"), indent=1)
    dst = os.path.join(out, "model.glb")
    if not (os.path.exists(dst) and os.path.getsize(dst) > 0):
        files = r["files"]
        f = next((x for x in files if x["fileType"] == "gltf"), None)
        assert f, "no gltf for %s (%s)" % (base_id, [x["fileType"] for x in files])
        j = json.loads(get(f["downloadUrl"] + "?scene_uuid=" + str(uuid.uuid4())))
        dl(j["filePath"], dst)
    record("| ACADEMY | model `%s` %s | https://www.blenderkit.com/asset-gallery-detail/%s/ | %s | %s | re-exported via Blender (2K JPEG) |"
           % (r.get("name"), base_id, base_id, {"cc_zero": "CC0", "royalty_free": "BlenderKit Royalty Free"}[lic],
              (r.get("author") or {}).get("fullName")))
    print("bk", base_id, r.get("name"), lic)


if __name__ == "__main__":
    cmd, aid = sys.argv[1:3]
    extra = sys.argv[3:]
    {"phtex": phtex, "acg": acg, "phmodel": phmodel, "bk": bk}[cmd](aid, *extra)
