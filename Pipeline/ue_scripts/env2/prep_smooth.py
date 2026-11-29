"""ENV2: gentle smoothing of the 0.25 m near heightmap (terrain/data/near.r16): removes the +-2 cm hm_near micro noise.
Gaussian sigma 0.6 m, change clamped to +-1.0 cm of the source, the outer 3.25 m blend band (= exact main-landscape seam) untouched,
and real features (berm footing cuts, ditches: |source - 4 m blur| > 6 cm) kept.  -> ue_assets_env2/packed_data/near_smooth.r16"""
import json, os, numpy as np
HERE = os.path.dirname(os.path.abspath(__file__))
TD = os.path.join(HERE, '..', 'terrain', 'data')
meta = json.load(open(os.path.join(TD, 'meta.json')))['near']
S = meta['size']; sz = meta['scale'][2]
q = np.fromfile(os.path.join(TD, 'near.r16'), '<u2').reshape(S, S)
h = (q.astype(np.float64) - 32768.0) * sz / 128.0       # cm
def blur(a, sig):
    p = int(3 * sig) + 2; b = np.pad(a, p, mode='reflect')
    ky = np.fft.fftfreq(b.shape[0])[:, None]; kx = np.fft.fftfreq(b.shape[1])[None, :]
    return np.real(np.fft.ifft2(np.fft.fft2(b) * np.exp(-2 * (np.pi * sig) ** 2 * (kx ** 2 + ky ** 2))))[p:-p, p:-p]
hs = blur(h, 0.6 / 0.25)
d = np.clip(hs - h, -1.0, 1.0)
feat = np.abs(h - blur(h, 4.0 / 0.25)) > 6.0
d[feat] = 0.0
band = 13                                               # 3.25 m at 0.25 m
w = np.zeros_like(h); w[band:-band, band:-band] = 1.0
w = np.minimum(w, blur(w, 2.0))                         # soft inner ramp, exactly 0 at the band
w[:band, :] = 0; w[-band:, :] = 0; w[:, :band] = 0; w[:, -band:] = 0
h2 = h + d * w
q2 = np.clip(np.round(h2 * 128.0 / sz + 32768.0), 0, 65535).astype('<u2')
out = '/mnt/c/Users/confido_employee/ue_assets_env2/packed_data/near_smooth.r16'
q2.tofile(out)
dd = (q2.astype(np.float64) - q) * sz / 128.0
print('changed %.1f%% texels, |d| max %.2f cm, rms %.3f cm, border max %.3f cm; micro-noise rms before %.2f after %.2f cm' % (
    100 * (dd != 0).mean(), np.abs(dd).max(), np.sqrt((dd ** 2).mean()),
    max(np.abs(dd[:band]).max(), np.abs(dd[-band:]).max(), np.abs(dd[:, :band]).max(), np.abs(dd[:, -band:]).max()),
    np.sqrt(((h - blur(h, 2.4)) ** 2).mean()), np.sqrt(((h2 - blur(h2, 2.4)) ** 2).mean())))
