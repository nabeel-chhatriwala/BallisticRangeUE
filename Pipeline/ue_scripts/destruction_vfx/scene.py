# W2 VFX scripted stills: builds a -BRScript file (lines "<world s> <console cmd>") from a scene list, and contact sheets.
#   python3 scene.py script <tag> <scene,...>   -> prints the script path (C:/Users/confido_employee/ue_shots/vfx/<tag>/script.txt)
#   python3 scene.py sheet <tag>                -> SHEET_<scene>.jpg rows of the stills (venv python with PIL)
import os
import sys

OUTW = "C:/Users/confido_employee/ue_shots/vfx"
OUT = "/mnt/c/Users/confido_employee/ue_shots/vfx"
SHOTS = [0.05, 0.25, 0.7, 2.0, 6.0]

# name: (camera eye, camera target, list of (dt, command) to trigger, extra pre-commands)
SH = (-945.7, -1800.4, 151.3)   # shooter for the concrete barrier
BARRIER = (-1441.6, -1545.5, 72.9)
CAM_B = (-1196.9, -1439.8, 140.4)
PALLET = (-840.2, -599.2, 49.5)
SH_P = (-1328.1, -260.1, 133.0)
CAM_P = (-890.5, -319.6, 120.3)
PLATE = (711.3, -302.6, 136.8)
SH_S = (172.8, -553.7, 220.3)
CAM_S = (567.2, -250.2, 175.0)
ROCK = (225.1, -720.8, 3.9)
SH_R = (-335.3, -523.3, 87.4)
CAM_R = (160.5, -585.9, 41.1)


def fire(gun, frm, to):
    return "br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f" % ((gun,) + frm + to)


def off(p, dx, dy, dz):
    return (p[0] + dx, p[1] + dy, p[2] + dz)


def near(cam, tgt, dist, side=0.0, up=0.0):
    """camera dist cm from tgt along tgt->cam, swung 'side' degrees about Z, raised 'up' cm"""
    import math
    d = [cam[i] - tgt[i] for i in range(3)]
    l = math.sqrt(sum(x * x for x in d))
    d = [x / l for x in d]
    a = math.radians(side)
    dx, dy = d[0] * math.cos(a) - d[1] * math.sin(a), d[0] * math.sin(a) + d[1] * math.cos(a)
    return (tgt[0] + dx * dist, tgt[1] + dy * dist, tgt[2] + d[2] * dist + up)


def fp(gun, cam, tgt):
    """first-person shot: from 30 cm right of / 10 cm below the camera to the target"""
    return fire(gun, off(cam, 0, 0, -10), tgt)


CB = near(CAM_B, BARRIER, 220)
CBS = near(CAM_B, BARRIER, 200, side=-55, up=10)      # side view of the same impact (shot from CB)
CP = near(CAM_P, PALLET, 200)
CS = near(CAM_S, PLATE, 300)
CR = near(CAM_R, ROCK, 200, up=30)
GROUND = off(BARRIER, 130, -150, -72.9)
CG = near(off(GROUND, 260, -60, 150), GROUND, 260)
SHED_CAM = (-69.2, -710.0, 60.0)       # under the shed roof (shade), sunlit range behind
SLAB = (35.0, -735.0, 3.0)
SCENES = {
    "shedPP": (SHED_CAM, SLAB, ["br.vfx.DustLit 1", fp("m700", SHED_CAM, SLAB)]),
    "shedVol": (SHED_CAM, off(SLAB, 0, -30, 0), ["br.vfx.DustLit 0", fp("m700", SHED_CAM, off(SLAB, 0, -30, 0))]),
    # real first-person shots through the whole pipeline (camera ~2 m away, bullet from the camera)
    "bar556": (CB, BARRIER, [fp("ar15", CB, BARRIER)]),
    "bar50": (CB, off(BARRIER, 0, 0, 12), [fp("m82", CB, off(BARRIER, 0, 0, 12))]),
    "barside": (CBS, off(BARRIER, 0, 0, -12), [fp("m700", CB, off(BARRIER, 0, 0, -12))]),
    "pallet308": (CP, PALLET, [fp("m700", CP, PALLET)]),
    "plate556": (CS, PLATE, [fp("ar15", CS, PLATE)]),
    "rock308": (CR, ROCK, [fp("m700", CR, ROCK)]),
    "dirt556": (CG, GROUND, [fp("ar15", CG, GROUND)]),
    # dust lighting A/B on the same kind of hit (volumetric-lit vs per-pixel forward-lit + VSM)
    "dustVol": (CB, off(BARRIER, 0, 0, -25), ["br.vfx.DustLit 0", fp("m700", CB, off(BARRIER, 0, 0, -25))]),
    "dustPP": (CB, off(BARRIER, 0, 0, 25), ["br.vfx.DustLit 1", fp("m700", CB, off(BARRIER, 0, 0, 25))]),
    "oldfx": (CB, off(BARRIER, 0, 0, 0), ["br.vfx.Mesh 0", "br.vfx.DustLit 0", fp("m82", CB, off(BARRIER, 0, 0, 0))]),
    "gpu50": (CB, off(BARRIER, 0, 0, -6), [fp("m82", CB, off(BARRIER, 0, 0, -6)), "@0.35 ProfileGPU", "@0.36 br.vfx.Stats 0"]),
    # steel dust check (QA review live4): FX-only hits on the barrier end face with the steel profiles (same code path as real hits)
    "steelAR": (CB, BARRIER, ["br.vfx.Impact steel_ar500 %.1f %.1f %.1f 0.893 0.386 0.246 3550 790 7.8" % off(BARRIER, 2, 1, 0)]),
    "steelAR50": (CB, BARRIER, ["br.vfx.Impact steel_ar500 %.1f %.1f %.1f 0.893 0.386 0.246 17900 860 12.9" % off(BARRIER, 2, 1, 0)]),
    "sheet556": (CB, BARRIER, ["br.vfx.Impact sheet_steel %.1f %.1f %.1f 0.893 0.386 0.246 1700 900 5.7" % off(BARRIER, 2, 1, 0),
                               "br.vfx.Impact sheet_steel %.1f %.1f %.1f -0.893 -0.386 -0.246 1500 850 5.7 1" % off(BARRIER, -30, -13, -8)]),
    "break": (CB, BARRIER, ["br.vfx.Break concrete %.1f %.1f %.1f 40" % off(BARRIER, 60, 60, 40)]),
}


def script(tag, names, tods):
    os.makedirs(os.path.join(OUT, tag), exist_ok=True)
    t = float(os.environ.get("START", "9"))
    L = ["# W2 VFX scene script %s" % tag, "%.2f br.destfx.Log 1" % (t - 1.0)]
    for tod in tods:
        L.append("%.2f br.tod %s" % (t, tod))
        t += 3.0
        for n in names:
            cam, tgt, cmds = SCENES[n]
            L.append("%.2f br.vfx.Clear" % t)
            L.append("%.2f br.LookAt %.1f %.1f %.1f %.1f %.1f %.1f" % ((t,) + cam + tgt))
            t += 2.5
            L.append("%.2f br.Shot %s/%s/%s_%s_0before.png" % (t - 0.3, OUTW, tag, n, tod))
            for c in cmds:
                dt = 0.0
                if c.startswith("@"):
                    d, c = c[1:].split(" ", 1)
                    dt = float(d)
                L.append("%.2f %s" % (t + dt, c))
            for i, s in enumerate(SHOTS):
                L.append("%.2f br.Shot %s/%s/%s_%s_%d_t%03d.png" % (t + s, OUTW, tag, n, tod, i + 1, int(s * 100)))
            L.append("%.2f br.vfx.Stats 0" % (t + SHOTS[-1] + 0.1))
            L.append("%.2f br.vfx.DustLit 1" % (t + SHOTS[-1] + 0.2))
            L.append("%.2f br.vfx.Mesh 1" % (t + SHOTS[-1] + 0.2))
            t += SHOTS[-1] + 0.6
        L.append("%.2f br.Reset" % t)
        t += 1.0
    L.append("%.2f br.vfx.Stats 1" % t)
    L.append("%.2f quit" % (t + 0.5))
    p = os.path.join(OUT, tag, "script.txt")
    with open(p, "w") as fh:
        fh.write("\n".join(L) + "\n")
    print("%s/%s/script.txt" % (OUTW, tag))


def sheet(tag):
    from PIL import Image, ImageDraw
    import glob
    d = os.path.join(OUT, tag)
    files = sorted(glob.glob(os.path.join(d, "*.png")))
    rows = {}
    for f in files:
        b = os.path.basename(f)[:-4]
        key = b.rsplit("_", 2)[0] if "_t" in b else b.rsplit("_", 1)[0]
        rows.setdefault(key, []).append(f)
    W = 480
    for key, fs in rows.items():
        fs = sorted(fs)
        ims = [Image.open(f).convert("RGB") for f in fs]
        h = int(ims[0].height * W / ims[0].width)
        out = Image.new("RGB", (W * len(ims), h + 18), (20, 20, 20))
        dr = ImageDraw.Draw(out)
        for i, (im, f) in enumerate(zip(ims, fs)):
            out.paste(im.resize((W, h)), (i * W, 18))
            dr.text((i * W + 4, 3), os.path.basename(f)[:-4], fill=(255, 255, 0))
        out.save(os.path.join(d, "SHEET_%s.jpg" % key), quality=88)
        print("SHEET_%s.jpg" % key)


if __name__ == "__main__":
    if sys.argv[1] == "script":
        script(sys.argv[2], sys.argv[3].split(","), (sys.argv[4] if len(sys.argv) > 4 else "Noon").split(","))
    else:
        sheet(sys.argv[2])
