# W9 MHCLOTH: scanned CC0 fabric sets (Poly Haven, see SOURCES.md) -> packed tiles for /Game/BRHumanCloth/Fabrics.
#   python -I prep_fabrics.py <raw2k dir> <api dir> <out dir> <out fabrics.json>
# Per fabric, two 2048^2 tiles (seamless, like the scans):
#   T_BRHC_F_<name>_D.png : RGB = albedo DETAIL = albedo / local mean (gaussian, wrap) * 0.5 (linear; the shader multiplies
#                           the garment's own macro colour by 2*D), A = ambient occlusion (scan AO)
#   T_BRHC_F_<name>_N.png : RG = tangent normal XY (DirectX, from the scan's nor_dx), B = roughness (scan), A = height (scan)
# fabrics.json: physical tile size (cm, from Poly Haven's measured dimensions, or the derived gauge), mean colour / roughness,
# weave period from the height FFT, and the shading defaults (cloth amount, fuzz, specular).
import sys, os, json
import numpy as np
from PIL import Image
from scipy import ndimage

RAW, API, OUT, OJ = sys.argv[1:5]
os.makedirs(OUT, exist_ok=True)
S = 2048


def load(path, mode):
    im = Image.open(path).convert(mode)
    if im.size != (S, S):
        im = im.resize((S, S), Image.LANCZOS)
    return np.asarray(im, np.float32) / 255.0


def srgb2lin(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def fft_period(h, dims_mm):
    hh = h - h.mean()
    F = np.abs(np.fft.fft2(hh)) ** 2
    fy = np.fft.fftfreq(S)[:, None] * S; fx = np.fft.fftfreq(S)[None, :] * S
    F[np.hypot(fx, fy) < 8] = 0
    j = np.argmax(F)
    y, x = np.unravel_index(j, F.shape)
    yy = y if y < S // 2 else y - S; xx = x if x < S // 2 else x - S
    return int(xx), int(yy), float(1.0 / np.hypot(xx / dims_mm[0], yy / dims_mm[1])), float(np.angle(np.fft.fft2(hh)[y, x]))


# name: (poly haven id, use, cloth amount 0..1 (UE Cloth shading), fuzz brightness, specular, physical scale factor, notes)
FAB = {
    "Denim":    ("denim_fabric_03", "jeans, work overall (cotton 3/1 twill)", 0.35, 0.55, 0.5, 1.0, "true scale"),
    "Jersey":   ("cotton_jersey", "t-shirts, knit tops (single jersey)", 0.85, 0.75, 0.5, 1.0, "true scale"),
    "Pique":    ("waffle_pique_cotton", "polo shirt (pique knit)", 0.8, 0.7, 0.5, 0.36,
                 "scaled to polo-pique gauge: cells 6.4 x 8.1 mm in the scan -> 2.3 x 2.9 mm (polo pique 2-3 mm cells)"),
    "Canvas":   ("book_pattern", "cargo pants (cotton canvas, plain weave)", 0.45, 0.55, 0.5, 1.0, "true scale"),
    "WoolRib":  ("knitted_fleece", "fisherman sweater (wool 1x1 rib, chunky gauge)", 1.0, 0.9, 0.45, 3.6,
                 "derived: knit wales 0.96 mm in the scan -> 3.5 mm (chunky wool gauge ~2.9 st/cm), 1x1 rib relief added on alternate wales"),
    "Suiting":  ("poly_wool_herringbone", "wool trousers (wool-blend herringbone)", 0.6, 0.6, 0.5, 1.0, "true scale"),
    "Leather":  ("brown_leather", "shoes / boots (grain leather)", 0.0, 0.0, 0.5, 0.5,
                 "scaled 0.5: shoe leather grain is finer than the 40 cm upholstery hide"),
    "LeatherWorn": ("fabric_leather_02", "worn work boots (creased leather)", 0.0, 0.0, 0.5, 0.4, "scaled 0.4 (boot-size creases)"),
    "Suede":    ("scuba_suede", "ankle boots (suede nap)", 0.9, 0.8, 0.35, 1.0, "true scale"),
    "Rubber":   ("rubber_tiles", "shoe soles (rubber)", 0.0, 0.0, 0.5, 1.0, "seam-free 20 cm crop of the 2 m gym-rubber scan, made tileable"),
}

CHROMA = {"Denim": 1.0, "Suiting": 0.5}
res = {}
for name, (pid, use, cloth, fuzz, spec, scale, note) in FAB.items():
    d = os.path.join(RAW, pid)
    info = json.load(open(os.path.join(API, "i_%s.json" % pid)))
    dims = info["dimensions"]  # mm
    alb = srgb2lin(load(os.path.join(d, "diff.jpg"), "RGB"))
    nrm = load(os.path.join(d, "nor.png"), "RGB")
    rough = load(os.path.join(d, "rough.jpg"), "L")
    ao = load(os.path.join(d, "ao.jpg"), "L")
    hgt = load(os.path.join(d, "disp.jpg"), "L")
    tile_mm = [dims[0] * scale, dims[1] * scale]
    if name == "Rubber":
        # pick the flattest 200 px window (no tile joints), make it tileable by a wrap cross-fade, upsample to 2048
        g = ndimage.gaussian_gradient_magnitude(hgt, 2.0) + ndimage.gaussian_gradient_magnitude(alb.mean(2), 2.0)
        win = 200
        sm = ndimage.uniform_filter(np.maximum(g, ndimage.maximum_filter(g, 9)), win)
        cy, cx = np.unravel_index(np.argmin(sm[win:-win, win:-win]), sm[win:-win, win:-win].shape)
        cy += win // 2 + win // 2; cx += win // 2 + win // 2
        sl = (slice(cy - win // 2, cy + win // 2), slice(cx - win // 2, cx + win // 2))

        def tileable(a):
            a = a[sl]
            n = a.shape[0]; b = np.roll(a, (n // 2, n // 2), (0, 1))
            w = np.minimum(np.arange(n), n - 1 - np.arange(n)).astype(np.float32); w = np.clip(w / (n * 0.25), 0, 1)
            m = np.minimum(w[:, None], w[None, :])
            if a.ndim == 3:
                m = m[..., None]
            return a * m + b * (1 - m)

        def up(a):
            if a.ndim == 3:
                return np.stack([np.asarray(Image.fromarray(a[..., k]).resize((S, S), Image.BICUBIC)) for k in range(a.shape[2])], 2)
            return np.asarray(Image.fromarray(a).resize((S, S), Image.BICUBIC))
        alb, rough, ao, hgt = (up(tileable(x)) for x in (alb, rough, ao, hgt))
        nrm = up(tileable(nrm))
        px_mm = dims[0] / 2048.0
        tile_mm = [win * px_mm, win * px_mm]
    per = fft_period(hgt, tile_mm)
    if name == "WoolRib":
        # 1x1 rib: every other wale raised (knit) / recessed (purl). Wale frequency from the height FFT (cycles across the tile).
        xx, yy, _, ph = fft_period(hgt, dims)
        k = abs(xx) if abs(xx) >= abs(yy) else abs(yy)
        x = np.arange(S, dtype=np.float32)[None, :] if abs(xx) >= abs(yy) else np.arange(S, dtype=np.float32)[:, None]
        if k % 2:
            k -= 1  # even number of wales -> the 2-wale rib stays seamless
        m = np.cos(np.pi * k * x / S + ph / 2.0)  # +1 on knit wales, -1 on purl
        m = np.broadcast_to(m, (S, S)).astype(np.float32)
        rib = 0.5 + 0.5 * m
        hgt = np.clip(hgt * (0.65 + 0.35 * rib) + 0.25 * (rib - 0.5), 0, 1)
        alb = alb * (0.78 + 0.22 * rib)[..., None]
        ao = ao * (0.8 + 0.2 * rib)
        # rib slope -> normal: d(height)/dx in tangent units (height range ~ 1.2 mm of yarn over a 3.5 mm wale)
        dm = -np.pi * k / S * np.sin(np.pi * k * x / S + ph / 2.0)
        dm = np.broadcast_to(dm, (S, S)).astype(np.float32)
        slope = 0.25 * 0.5 * dm * (S / (tile_mm[0])) * 1.2  # dh/dx (mm/mm) for a 1.2 mm relief
        n = nrm * 2 - 1
        if abs(xx) >= abs(yy):
            n[..., 0] += -slope
        else:
            n[..., 1] += -slope
        n /= np.linalg.norm(n, axis=2, keepdims=True)
        nrm = n * 0.5 + 0.5
    # albedo detail: ratio to the local mean (sigma ~ 6 weave periods, min 12 px) -> only weave-scale colour contrast survives,
    # the scan's blotches / lighting gradients (which would make the tiling visible) go
    sig = max(12.0, min(60.0, 6.0 * per[2] / tile_mm[0] * S))
    mean = np.stack([ndimage.gaussian_filter(alb[..., k], sig, mode="wrap") for k in range(3)], 2)
    # luminance ratio + only as much per-channel (chroma) contrast as the fabric really has: denim's white weft over the indigo
    # warp is the look; for the other scans the dark channels' ratio is sensor noise (yellow / cyan speckle)
    lw = np.array([0.2126, 0.7152, 0.0722], np.float32)
    lum = (alb * lw).sum(2, keepdims=True); lmean = (mean * lw).sum(2, keepdims=True)
    lr = lum / np.maximum(lmean, 1e-4)
    cr = (alb / np.maximum(mean, 1e-4)) / np.maximum(lr, 1e-3)
    chroma = CHROMA.get(name, 0.12)
    det = np.clip(lr * (1.0 + (cr - 1.0) * chroma), 0, 1.999) * 0.5
    ao_n = np.clip(ao / max(1e-3, float(np.percentile(ao, 90))), 0, 1)
    D = np.dstack([det, ao_n])
    N = np.dstack([nrm[..., 0], nrm[..., 1], rough, hgt])
    Image.fromarray((np.clip(D, 0, 1) * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(OUT, "T_BRHC_F_%s_D.png" % name))
    Image.fromarray((np.clip(N, 0, 1) * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(OUT, "T_BRHC_F_%s_N.png" % name))
    linmean = alb.reshape(-1, 3).mean(0)
    res[name] = {"source": "Poly Haven '%s' (%s), CC0" % (info.get("name", pid), pid), "url": "https://polyhaven.com/a/%s" % pid,
                 "authors": info.get("authors"), "scan_dimensions_mm": [round(x, 1) for x in dims], "scale": scale,
                 "tile_cm": [round(tile_mm[0] / 10.0, 3), round(tile_mm[1] / 10.0, 3)], "note": note, "use": use,
                 "weave_peak": {"cycles_xy": per[:2], "period_mm": round(per[2], 3)}, "detail_sigma_px": round(sig, 1),
                 "mean_albedo_lin": [round(float(x), 4) for x in linmean], "mean_rough": round(float(rough.mean()), 3),
                 "cloth": cloth, "fuzz": fuzz, "specular": spec}
    print("MHCLOTH fabric %-11s %-22s tile %.1f x %.1f cm  weave %.2f mm  sigma %.0f px  rough %.2f" % (
        name, pid, tile_mm[0] / 10, tile_mm[1] / 10, per[2], sig, rough.mean()))
json.dump(res, open(OJ, "w"), indent=1)
