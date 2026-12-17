# W14 ACADEMY: the exact rendered / collision ground (m) of the two landscapes, from data/heights.npz (written by prep_terrain.py).
import os
import numpy as np
import layout as LY

HERE = os.path.dirname(os.path.abspath(__file__))
F = LY.FAR; N = LY.NEAR
SPAN_N = N["quad"] * (LY.near_size() - 1)


def tri_sample(Hq, x0, y0, q, X, Y):
    """UE landscape surface: per quad split along the (0,0)-(1,1) diagonal (u = X frac, v = Y frac)"""
    c = (np.asarray(X, np.float64) - x0) / q; r = (np.asarray(Y, np.float64) - y0) / q
    n = Hq.shape[0]
    c0 = np.clip(np.floor(c).astype(np.int64), 0, n - 2); r0 = np.clip(np.floor(r).astype(np.int64), 0, n - 2)
    u = np.clip(c - c0, 0, 1); v = np.clip(r - r0, 0, 1)
    h00 = Hq[r0, c0]; h01 = Hq[r0, c0 + 1]; h10 = Hq[r0 + 1, c0]; h11 = Hq[r0 + 1, c0 + 1]
    return np.where(u >= v, h00 + (h01 - h00) * u + (h11 - h01) * v, h00 + (h10 - h00) * v + (h11 - h10) * u)


class Ground:
    def __init__(self, far=None, near=None):
        if far is None:
            d = np.load(HERE + "/data/heights.npz")
            far, near = d["far"].astype(np.float64), d["near"].astype(np.float64)
        self.far = far; self.near = near

    def __call__(self, X, Y):
        X = np.asarray(X, np.float64); Y = np.asarray(Y, np.float64)
        hf = tri_sample(self.far, F["x0"], F["y0"], F["quad"], X, Y)
        inside = (X > N["x0"]) & (X < N["x0"] + SPAN_N) & (Y > N["y0"]) & (Y < N["y0"] + SPAN_N)
        hn = tri_sample(self.near, N["x0"], N["y0"], N["quad"], X, Y)
        return np.where(inside, hn, hf)

    def z(self, x, y):
        return float(self(np.array([x]), np.array([y]))[0])

    def zmax(self, x, y, r):
        """highest ground within a radius (footprint test)"""
        a = np.linspace(0, 2 * np.pi, 13)
        xs = np.concatenate([[x], x + r * np.cos(a), x + 0.5 * r * np.cos(a)]); ys = np.concatenate([[y], y + r * np.sin(a), y + 0.5 * r * np.sin(a)])
        return float(self(xs, ys).max())

    def zmin(self, x, y, r):
        a = np.linspace(0, 2 * np.pi, 13)
        xs = np.concatenate([[x], x + r * np.cos(a), x + 0.5 * r * np.cos(a)]); ys = np.concatenate([[y], y + r * np.sin(a), y + 0.5 * r * np.sin(a)])
        return float(self(xs, ys).min())
