"""WORLD3: 4K terrain layer slices (same CC0 sets / slot order / calibration as BallisticRange pack_terrain_textures.py,
which made the 2K slices) -> C:/Users/confido_employee/ue_assets_world/terrain4k/{alb,nrao}_<i>.png
  alb  : sRGB albedo (calibrated like the Godot packer, then per-channel gain-matched to the current 2K slice mean so the
         landscape shader palettes / LMEAN / CMEAN stay valid), A = height (1..99 % normalised displacement)
  nrao : R,G = OpenGL normal xy, B = roughness, A = AO (linear)
run: ~/ai-video/venv/bin/python -I prep_terrain4k.py [layers...]"""
import os, sys, glob, numpy as np, cv2
DL = '/mnt/c/Users/confido_employee/ue_assets_world/dl'
OUT = '/mnt/c/Users/confido_employee/ue_assets_world/terrain4k'
OLD = '/mnt/c/Users/confido_employee/ue_scripts/terrain/data/slices'
S = 4096
LUMA = np.array([0.2126, 0.7152, 0.0722], np.float32)
def acg(n): return dict(col=f'{n}/{n}_4K-JPG_Color.jpg', nrm=f'{n}/{n}_4K-JPG_NormalGL.jpg', rough=f'{n}/{n}_4K-JPG_Roughness.jpg',
                        ao=f'{n}/{n}_4K-JPG_AmbientOcclusion.jpg', h=f'{n}/{n}_4K-JPG_Displacement.jpg')
def ph(n): return dict(col=f'{n}/{n}_Diffuse_4k.*', nrm=f'{n}/{n}_nor_gl_4k.*', rough=f'{n}/{n}_Rough_4k.*',
                       ao=f'{n}/{n}_AO_4k.*', h=f'{n}/{n}_Displacement_4k.*')
LAYERS = [('lawn', acg('Grass004'), None, None),
          ('meadow', acg('Grass001'), None, None),
          ('dirt', ph('dry_ground_rocks'), 0.20, 0.34),
          ('gravel', ph('gravel_floor_02'), 0.27, 0.16, 0.8),
          ('forest', ph('forest_leaves_04'), 0.12, 0.42),
          ('rock', ph('rocks_ground_02'), 0.24, 0.25),
          ('road', ph('gravel_road'), 0.23, 0.18, 1.0, (1.13, 0.99, 0.80)),
          ('mud', ph('muddy_tracks'), 0.12, 0.38)]
def load(path, gray=False):
    g = sorted(glob.glob(os.path.join(DL, path)))
    if not g: print('MISSING', path); return None
    a = cv2.imread(g[0], cv2.IMREAD_UNCHANGED)
    if a.ndim == 3: a = a[..., :3][..., ::-1]
    a = a.astype(np.float32) / (65535.0 if a.dtype == np.uint16 else 255.0)
    if gray and a.ndim == 3: a = a[..., 0]
    if a.shape[0] != S or a.shape[1] != S:
        a = cv2.resize(a, (S, S), interpolation=cv2.INTER_AREA if a.shape[0] > S else cv2.INTER_CUBIC)
    return a
def s2l(c): return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
def l2s(c): c = np.clip(c, 0, 1); return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)
def sat(c): return (c.max() - c.min()) / max(c.max(), 1e-6)
def save(path, arr):
    u8 = (np.clip(arr, 0, 1) * 255 + 0.5).astype(np.uint8)
    cv2.imwrite(path, np.dstack([u8[..., 2], u8[..., 1], u8[..., 0], u8[..., 3]]))
only = [int(x) for x in sys.argv[1:]]
os.makedirs(OUT, exist_ok=True)
for i, Ld in enumerate(LAYERS):
    if only and i not in only: continue
    name, f, tgt, smax = Ld[:4]; contrast = Ld[4] if len(Ld) > 4 else 1.0; chroma = Ld[5] if len(Ld) > 5 else None
    col = load(f['col']); nrm = load(f['nrm']); rough = load(f['rough'], True); ao = load(f['ao'], True); h = load(f['h'], True)
    lin = s2l(col)
    if tgt is not None:
        lum = (lin * LUMA).sum(-1, keepdims=True)
        k = 1.0
        for _ in range(30):
            m = (lum + (lin - lum) * k).reshape(-1, 3).mean(0)
            if sat(l2s(m)) <= smax: break
            k *= 0.93
        lin = lum + (lin - lum) * k
        if contrast != 1.0:
            ll = np.log(np.maximum((lin * LUMA).sum(-1, keepdims=True), 1e-4)); m0 = float(ll.mean())
            lin = lin * np.exp((ll - m0) * (contrast - 1.0))
        if chroma is not None:
            m = lin.reshape(-1, 3).mean(0); tc = np.array(chroma, np.float32); tc = tc / float((tc * LUMA).sum())
            lin = lin * (tc / (m / float((m * LUMA).sum())))
        lin = lin * (tgt / float((lin * LUMA).sum(-1).mean()))
    # gain-match to the current (2K) slice's mean linear colour
    old = cv2.imread(f'{OLD}/alb_{i}.png', cv2.IMREAD_UNCHANGED)[..., :3][..., ::-1].astype(np.float32) / 255.0
    om = s2l(old).reshape(-1, 3).mean(0); nm = lin.reshape(-1, 3).mean(0)
    g = om / np.maximum(nm, 1e-5)
    lin = lin * g
    hh = (h - np.percentile(h, 1)) / max(1e-4, np.percentile(h, 99) - np.percentile(h, 1))
    A = np.dstack([l2s(lin), np.clip(hh, 0, 1)])
    N = np.dstack([nrm[..., 0], nrm[..., 1], np.clip(rough, 0, 1), ao if ao is not None else np.ones_like(rough)])
    # old nrao stats for reference
    on = cv2.imread(f'{OLD}/nrao_{i}.png', cv2.IMREAD_UNCHANGED).astype(np.float32) / 255.0
    save(f'{OUT}/alb_{i}.png', A); save(f'{OUT}/nrao_{i}.png', N)
    print('LAYER %d %-7s gain %s  new mean lin %s old %s  rough new %.3f old %.3f  ao new %.3f old %.3f  h-mean %.2f old %.2f' % (
        i, name, np.round(g, 3).tolist(), np.round(lin.reshape(-1, 3).mean(0), 4).tolist(), np.round(om, 4).tolist(),
        float(rough.mean()), float(on[..., 0].mean()), float(N[..., 3].mean()), float(on[..., 3].mean()),
        float(np.clip(hh, 0, 1).mean()), float(old.mean() * 0 + cv2.imread(f'{OLD}/alb_{i}.png', cv2.IMREAD_UNCHANGED)[..., 3].mean() / 255.0)))
    sys.stdout.flush()
