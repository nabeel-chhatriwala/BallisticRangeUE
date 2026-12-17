# W14 KIT: pack downloaded PBR sets into UE-ready textures (BC / N(DX) / ARM = AO, Roughness, Metal), decal RGBA, the
# leak-streak mask atlas and a procedural tileable grime noise.
#   ~/ai-video/venv/bin/python -I pack_tex.py <src tex root> <out root>
# Downloads are untrusted: this script only reads image files by explicit name from the src root.
import os, sys, shutil
import numpy as np
from PIL import Image

SRC, OUT = sys.argv[1], sys.argv[2]
SETS = {
    # short name: (source id, kind) kind: ph | acg
    "Stucco": ("white_stucco_02", "ph"), "PlasterSmooth": ("painted_plaster_wall", "ph"),
    "PlasterDamaged": ("damaged_plaster", "ph"), "Sandstone": ("sandstone_blocks_04", "ph"),
    "SandstoneRustic": ("white_sandstone_blocks_02", "ph"), "Slate": ("roof_slates_02", "ph"), "Granite": ("granite_tile", "ph"),
    "Setts": ("cobblestone_square", "ph"), "PrecastConcrete": ("concrete_wall_008", "ph"),
    "PaintedPlanks": ("distressed_painted_planks", "ph"), "MetalPlate": ("metal_plate", "ph"),
    "RollerShutter": ("painted_metal_shutter", "ph"), "CopperPatina": ("green_metal_rust", "ph"),
    "Corrugated": ("corrugated_iron", "ph"), "Timber": ("wood_shutter", "ph"), "Brick": ("Bricks101", "acg"),
    "ClayPantile": ("RoofingTiles006", "acg"), "ClayPlain": ("RoofingTiles012A", "acg"), "Asphalt": ("Asphalt031", "acg"),
    "AsphaltWorn": ("Road007", "acg"), "Concrete": ("Concrete031", "acg"),
}
DECALS = {"RoadLines": "RoadLines019A", "AsphaltPatch": "AsphaltDamageSet001", "Manhole": "ManholeCover011"}
LEAKS = ["Leaking012A", "Leaking014A", "Leaking016B", "Leaking018A"]


def p(*a):
    return os.path.join(SRC, *a)


def L(path, size=None):
    im = Image.open(path)
    im.load()
    if size and im.size != size:
        im = im.resize(size, Image.LANCZOS)
    return im


def out(name, sub):
    d = os.path.join(OUT, sub)
    os.makedirs(d, exist_ok=True)
    return os.path.join(d, name)


def pack_set(short, sid, kind):
    if kind == "ph":
        bc, nm, arm = p(sid, sid + "_Diffuse_2k.jpg"), p(sid, sid + "_nor_dx_2k.jpg"), p(sid, sid + "_arm_2k.jpg")
        shutil.copyfile(bc, out("T_Kit_%s_BC.jpg" % short, short))
        shutil.copyfile(nm, out("T_Kit_%s_N.jpg" % short, short))
        shutil.copyfile(arm, out("T_Kit_%s_ARM.jpg" % short, short))
    else:
        base = p(sid, sid + "_2K-JPG_")
        shutil.copyfile(base + "Color.jpg", out("T_Kit_%s_BC.jpg" % short, short))
        shutil.copyfile(base + "NormalDX.jpg", out("T_Kit_%s_N.jpg" % short, short))
        r = L(base + "Roughness.jpg").convert("L")
        a = L(base + "AmbientOcclusion.jpg", r.size).convert("L") if os.path.exists(base + "AmbientOcclusion.jpg") else Image.new("L", r.size, 255)
        m = L(base + "Metalness.jpg", r.size).convert("L") if os.path.exists(base + "Metalness.jpg") else Image.new("L", r.size, 0)
        Image.merge("RGB", (a, r, m)).save(out("T_Kit_%s_ARM.jpg" % short, short), quality=95)
    print("set", short)


def pack_decal(short, sid):
    base = p(sid, sid + "_2K-JPG_")
    c = L(base + "Color.jpg").convert("RGB")
    o = L(base + "Opacity.jpg", c.size).convert("L")
    rgba = Image.merge("RGBA", (*c.split(), o))
    rgba.save(out("T_Kit_Decal_%s_BCA.png" % short, "Decals"))
    shutil.copyfile(base + "NormalDX.jpg", out("T_Kit_Decal_%s_N.jpg" % short, "Decals"))
    r = L(base + "Roughness.jpg", c.size).convert("L")
    a = L(base + "AmbientOcclusion.jpg", c.size).convert("L") if os.path.exists(base + "AmbientOcclusion.jpg") else Image.new("L", c.size, 255)
    mm = L(base + "Metalness.jpg", c.size).convert("L") if os.path.exists(base + "Metalness.jpg") else Image.new("L", c.size, 0)
    Image.merge("RGB", (a, r, mm)).save(out("T_Kit_Decal_%s_ARM.jpg" % short, "Decals"), quality=95)
    print("decal", short)


def pack_leaks():
    chans = []
    for sid in LEAKS:
        d = np.asarray(L(p(sid, sid + "_2K-JPG_Displacement.jpg")).convert("L"), dtype=np.float32)
        d = d / max(1.0, float(np.percentile(d, 99.7)))
        chans.append(Image.fromarray((np.clip(d, 0, 1) * 255).astype(np.uint8), "L"))
    Image.merge("RGBA", chans).save(out("T_Kit_Leaks.png", "Weathering"))
    print("leaks")


def tile_noise(n, beta, seed):
    """tileable fractal noise: white noise filtered by 1/f^beta in the frequency domain, normalised to 0..1"""
    rng = np.random.default_rng(seed)
    w = rng.standard_normal((n, n))
    fx = np.fft.fftfreq(n)[:, None]
    fy = np.fft.fftfreq(n)[None, :]
    f = np.sqrt(fx * fx + fy * fy)
    f[0, 0] = 1.0
    spec = np.fft.fft2(w) / (f ** beta)
    spec[0, 0] = 0
    r = np.real(np.fft.ifft2(spec))
    r = (r - r.mean()) / (r.std() + 1e-9)
    return np.clip(0.5 + r * 0.18, 0, 1)


def pack_noise():
    n = 1024
    a = tile_noise(n, 1.6, 11)     # large blotches
    b = tile_noise(n, 1.1, 23)     # medium
    c = tile_noise(n, 0.5, 37)     # fine speckle
    img = np.stack([a, b, c], -1)
    Image.fromarray((img * 255).astype(np.uint8), "RGB").save(out("T_Kit_GrimeNoise.png", "Weathering"))
    print("noise")


def make_dial():
    """procedural tower-clock dial (opal-white enamel, black chapter ring, baton markers, hands at 10:08)"""
    from PIL import ImageDraw
    n = 1024
    im = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    c = n / 2.0
    d.ellipse([4, 4, n - 4, n - 4], fill=(236, 232, 218, 255))
    d.ellipse([18, 18, n - 18, n - 18], outline=(25, 24, 22, 255), width=10)
    d.ellipse([120, 120, n - 120, n - 120], outline=(25, 24, 22, 255), width=6)
    import math
    for i in range(60):
        a = math.radians(i * 6)
        r0, r1 = (n / 2 - 40, n / 2 - 118) if i % 5 == 0 else (n / 2 - 40, n / 2 - 70)
        w = 22 if i % 5 == 0 else 6
        d.line([c + r0 * math.sin(a), c - r0 * math.cos(a), c + r1 * math.sin(a), c - r1 * math.cos(a)], fill=(25, 24, 22, 255), width=w)
    for (ang, ln, wd) in ((304.0, 0.27, 30), (48.0, 0.40, 18)):
        a = math.radians(ang)
        d.line([c - 40 * math.sin(a), c + 40 * math.cos(a), c + n * ln * math.sin(a), c - n * ln * math.cos(a)], fill=(20, 20, 20, 255), width=wd)
    d.ellipse([c - 26, c - 26, c + 26, c + 26], fill=(20, 20, 20, 255))
    im.save(out("T_Kit_ClockDial.png", "Misc"))
    print("dial")


make_dial()
for k, (sid, kind) in SETS.items():
    pack_set(k, sid, kind)
for k, sid in DECALS.items():
    pack_decal(k, sid)
pack_leaks()
pack_noise()
print("PACK DONE")
