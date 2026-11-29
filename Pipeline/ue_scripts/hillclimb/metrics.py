"""Image metrics for look-matching against reference screenshots.
usage: python -I metrics.py [--json out.json] img1 img2 ...   (all resized to 1920x1080 area-equivalent)
Metrics (all on sRGB 0..1):
 luma_mean, luma_p1,p5,p50,p95,p99, contrast (p95-p5), chroma_mean (CIELab C*), sat_hsv_mean,
 warmth (mean R/B ratio, log), shadow_tint_b_minus_r (p<=25% luma), hi_tint_b_minus_r (p>=90%),
 lap_var (sharpness; laplacian variance on luma at 1920 wide), edge_density (sobel mag>0.08 fraction),
 local_contrast (mean of per-32px-block luma std), hf_ratio (energy above 1/8 nyquist / total), dark_frac(<0.05), bright_frac(>0.9)
"""
import sys, json, numpy as np
from PIL import Image
Image.MAX_IMAGE_PIXELS = None
def load(p):
    im = Image.open(p).convert("RGB")
    w, h = im.size; s = 1920 / w
    return np.asarray(im.resize((1920, max(1, int(h * s))), Image.LANCZOS), dtype=np.float32) / 255.0
def lin(c): return np.where(c <= 0.04045, c/12.92, ((c+0.055)/1.055)**2.4)
def metrics(a):
    L = 0.2126*a[...,0] + 0.7152*a[...,1] + 0.0722*a[...,2]
    m = {}
    for q in (1,5,50,95,99): m[f"luma_p{q}"] = float(np.percentile(L, q))
    m["luma_mean"] = float(L.mean()); m["contrast"] = m["luma_p95"] - m["luma_p5"]
    mx = a.max(-1); mn = a.min(-1); sat = np.where(mx > 1e-4, (mx-mn)/np.maximum(mx,1e-4), 0)
    m["sat_hsv_mean"] = float(sat.mean())
    lab_a = (a[...,0] - a[...,1]); lab_b = 0.5*(a[...,0]+a[...,1]) - a[...,2]
    m["chroma_mean"] = float(np.sqrt(lab_a**2 + lab_b**2).mean())
    m["warmth"] = float(np.log((a[...,0].mean()+1e-4)/(a[...,2].mean()+1e-4)))
    lo = L <= np.percentile(L, 25); hi = L >= np.percentile(L, 90)
    m["shadow_tint_b_minus_r"] = float((a[...,2][lo] - a[...,0][lo]).mean())
    m["hi_tint_b_minus_r"] = float((a[...,2][hi] - a[...,0][hi]).mean())
    k = L
    lap = (-4*k[1:-1,1:-1] + k[:-2,1:-1] + k[2:,1:-1] + k[1:-1,:-2] + k[1:-1,2:])
    m["lap_var"] = float(lap.var()*1000)
    gx = k[1:-1,2:] - k[1:-1,:-2]; gy = k[2:,1:-1] - k[:-2,1:-1]
    m["edge_density"] = float((np.sqrt(gx**2+gy**2) > 0.08).mean())
    H, W = L.shape; bs = 32; hh, ww = H//bs*bs, W//bs*bs
    blk = L[:hh,:ww].reshape(hh//bs, bs, ww//bs, bs).std(axis=(1,3)); m["local_contrast"] = float(blk.mean())
    F = np.abs(np.fft.rfft2(L - L.mean()))**2
    fy = np.fft.fftfreq(H)[:,None]; fx = np.fft.rfftfreq(W)[None,:]; r = np.sqrt(fx**2 + fy**2)
    m["hf_ratio"] = float(F[r > 0.0625].sum() / F.sum())
    m["dark_frac"] = float((L < 0.05).mean()); m["bright_frac"] = float((L > 0.9).mean())
    return m
if __name__ == "__main__":
    args = sys.argv[1:]; out = None
    if args and args[0] == "--json": out = args[1]; args = args[2:]
    res = {p: metrics(load(p)) for p in args}
    if out: json.dump(res, open(out, "w"), indent=1)
    keys = list(next(iter(res.values())).keys()) if res else []
    print("%-34s" % "image" + " ".join("%9s" % k[:9] for k in keys))
    for p, m in res.items(): print("%-34s" % p.replace("\\","/").split("/")[-1][:34] + " ".join("%9.3f" % m[k] for k in keys))
