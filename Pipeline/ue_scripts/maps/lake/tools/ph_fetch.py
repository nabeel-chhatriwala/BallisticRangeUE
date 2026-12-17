import json, os, sys, urllib.request
UA = {"User-Agent": "Mozilla/5.0 (asset-fetch)"}
DST = "/mnt/c/Users/confido_employee/ue_assets_w14/lake/ph"
def get(u):
    return urllib.request.urlopen(urllib.request.Request(u, headers=UA), timeout=60).read()
for aid in sys.argv[1:]:
    f = json.loads(get("https://api.polyhaven.com/files/" + aid))
    os.makedirs(DST + "/" + aid, exist_ok=True)
    for key, short in (("Diffuse", "diff"), ("nor_gl", "nor_gl"), ("arm", "arm")):
        e = f.get(key, {}).get("2k", {}).get("jpg") or f.get(key, {}).get("2k", {}).get("png")
        if not e:
            print(aid, "missing", key); continue
        out = "%s/%s/%s_%s_2k.%s" % (DST, aid, aid, short, e["url"].rsplit(".", 1)[1])
        if not os.path.exists(out):
            open(out, "wb").write(get(e["url"]))
        print(aid, short, os.path.getsize(out))
