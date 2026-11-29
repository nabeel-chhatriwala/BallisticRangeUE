# mkcfg.py <tag> <gun> <name:x,y,z,rx,ry,rz[,fovofs]> ... -> frames_cfg.json (absolute hip framing vs the gun's legacy row)
import json, sys
LEG = {"ar15": ((0.18,-0.09,-0.30),(1,6,-8)), "m700": ((0.20,-0.12,-0.36),(1,8,-10)), "m82": ((0.10,-0.09,-0.07),(2,7,-6)),
       "p17": ((0.35,-0.10,0.04),(1,25,10))}
tag, gun = sys.argv[1], sys.argv[2]
vs = []
for a in sys.argv[3:]:
    n, v = a.split(":", 1); extra = {}
    if ";" in v:
        v, *ex = v.split(";")
        extra = dict(e.split("=", 1) for e in ex)
    f = [float(x) for x in v.split(",")]
    g = gun
    if "@" in n: n, g = n.split("@")
    p, r = LEG[g]
    o = [f[i]-p[i] for i in range(3)] + [f[3+i]-r[i] for i in range(3)]
    vs.append({"name": n, "gun": g, "cvars": {"br.vm.Frame": 0, "br.vm.HipOfs": " ".join("%.4f" % x for x in o), "br.vm.FovOfs": f[6] if len(f) > 6 else 0, **extra}})
json.dump({"tag": tag, "tod": "19", "frames": 32, "variants": vs}, open("/mnt/c/Users/confido_employee/ue_scripts/viewmodel3/frames_cfg.json", "w"), indent=1)
