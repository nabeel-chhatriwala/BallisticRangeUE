"""Post-grade the W3 shed concrete tile: linear mean -> 0.27 (weathered slab under a roof), seamless periodic low-frequency mottling
(+-14 %), keeps the baked detail. In: baked/W3_shed_concrete/W3_shed_concrete_albedo.jpg  Out: ..._albedo_g.jpg"""
import numpy as np, cv2
P = '/mnt/c/Users/confido_employee/ue_assets_world/baked/W3_shed_concrete/W3_shed_concrete_albedo'
a = cv2.imread(P + '.jpg')[..., ::-1].astype(np.float32) / 255.0
lin = np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)
H, W = lin.shape[:2]
y, x = np.mgrid[0:H, 0:W].astype(np.float32)
rng = np.random.default_rng(4)
m = np.zeros((H, W), np.float32)
for fx, fy, amp in [(1, 0, 1.0), (0, 1, 1.0), (1, 1, 0.8), (2, 1, 0.6), (1, 2, 0.6), (3, 2, 0.35), (2, 3, 0.35), (4, 3, 0.2), (5, 4, 0.15)]:
    for s in (1, -1):
        ph = rng.uniform(0, 2 * np.pi)
        m += amp * np.cos(2 * np.pi * (fx * x / W + s * fy * y / H) + ph)
m /= np.abs(m).max()
lin *= (1.0 + 0.14 * m)[..., None]
Y = (lin * [0.2126, 0.7152, 0.0722]).sum(-1)
lin *= 0.27 / Y.mean()
Y = (lin * [0.2126, 0.7152, 0.0722]).sum(-1)
print('graded Y mean %.3f p5 %.3f p95 %.3f' % (Y.mean(), np.percentile(Y, 5), np.percentile(Y, 95)))
s = np.where(lin <= 0.0031308, lin * 12.92, 1.055 * np.clip(lin, 0, 1) ** (1 / 2.4) - 0.055)
cv2.imwrite(P + '_g.jpg', (np.clip(s, 0, 1) * 255 + 0.5).astype(np.uint8)[..., ::-1], [cv2.IMWRITE_JPEG_QUALITY, 93])
