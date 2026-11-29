"""Destruction sound bank (agent FXTEST): physically-motivated synthesis, no external recordings.

usage: ~/ai-video/venv/bin/python -I gen_audio.py <out_dir> [--spectro]
Writes <out_dir>/dest_<name>_<n>.wav (48 kHz mono 16-bit, peak -3 dBFS for impacts / breaks, lower for debris),
imported as /Game/BRDestruction/Audio/SW_dest_<name>_<n> by import_content.py and played by BRDestFx via Play3D("dest_...").

Models
  impact = contact transient (half-sine force pulse of width tau -> spectrum rolls off above ~1/tau) driving a set of
           damped modes of the struck object (frequency / decay ranges per material: wood low-Q 150-2700 Hz, sheet metal
           inharmonic plate modes up to 6 kHz ringing ~1 s, glass / ceramic bright high-Q modes, rubber / sand heavily damped)
  fracture = trains of sharp clicks (fibre snaps, crack fronts)
  fragments = granular clatter: N small modal grains whose onsets follow the fall / bounce statistics of the pieces
  flows = shaped band-limited noise (air out of a tyre, sand pouring)
"""
import os
import zlib
import sys

import numpy as np
from scipy import signal

SR = 48000


def T(d):
    return np.arange(int(d * SR)) / SR


def bp_noise(rng, n, lo, hi, order=2):
    x = rng.standard_normal(n)
    lo = max(lo, 20.0)
    hi = min(hi, SR / 2 * 0.95)
    sos = signal.butter(order, [lo, hi], btype="band", fs=SR, output="sos")
    return signal.sosfilt(sos, x)


def lp(x, f, order=2):
    return signal.sosfilt(signal.butter(order, f, btype="low", fs=SR, output="sos"), x)


def hp(x, f, order=2):
    return signal.sosfilt(signal.butter(order, f, btype="high", fs=SR, output="sos"), x)


def env_exp(n, tau, attack=0.0005):
    t = np.arange(n) / SR
    a = np.minimum(1.0, t / max(attack, 1e-5))
    return a * np.exp(-t / tau)


def modes(rng, n, freqs, t60s, amps):
    t = np.arange(n) / SR
    y = np.zeros(n)
    for f, d, a in zip(freqs, t60s, amps):
        if f >= SR / 2 * 0.95:
            continue
        y += a * np.exp(-6.91 * t / d) * np.sin(2 * np.pi * f * t + rng.uniform(0, 2 * np.pi))
    return y


def pulse(tau):
    """half-sine contact force of width tau (s), unit area"""
    m = max(2, int(tau * SR))
    p = np.sin(np.pi * np.arange(m) / m)
    return p / p.sum()


def excite(y, tau):
    return np.convolve(y, pulse(tau))[: len(y)]


def place(dst, src, t0, gain=1.0):
    i = int(t0 * SR)
    if i >= len(dst):
        return
    m = min(len(src), len(dst) - i)
    dst[i:i + m] += src[:m] * gain


def grain(rng, f_lo, f_hi, t60_lo, t60_hi, nmodes=2, dur=None):
    d = rng.uniform(t60_lo, t60_hi)
    n = int((dur or d * 1.2) * SR)
    f0 = np.exp(rng.uniform(np.log(f_lo), np.log(f_hi)))
    fr = [f0 * r for r in [1.0, rng.uniform(1.4, 2.9), rng.uniform(2.9, 5.1)][:nmodes]]
    g = modes(rng, n, fr, [d, d * 0.6, d * 0.4][:nmodes], [1.0, 0.5, 0.25][:nmodes])
    return excite(g, rng.uniform(0.00008, 0.0003))


def clatter(rng, y, count, t_start, t_mean, f_lo, f_hi, t60_lo, t60_hi, amp, decay_t=None, nmodes=2, cluster=None):
    """fragments landing / bouncing: exponential onset times, amplitude falls with time"""
    for _ in range(count):
        if cluster and rng.uniform() < cluster[2]:
            t0 = rng.normal(cluster[0], cluster[1])
        else:
            t0 = t_start + rng.exponential(t_mean)
        if t0 < 0:
            continue
        a = amp * rng.uniform(0.25, 1.0) * (np.exp(-(t0 - t_start) / decay_t) if decay_t else 1.0)
        place(y, grain(rng, f_lo, f_hi, t60_lo, t60_hi, nmodes), t0, a)


def clicks(rng, y, count, t0, spread, lo, hi, amp, width=0.0015):
    for _ in range(count):
        t = t0 + rng.uniform(0, spread)
        n = int(width * rng.uniform(0.5, 1.5) * SR) + 8
        c = bp_noise(rng, n, lo, hi) * env_exp(n, width * 0.4)
        place(y, c, t, amp * rng.uniform(0.3, 1.0))


def finish(y, peak=0.708, fade=0.01, hp_f=35.0):
    y = hp(y, hp_f)
    n = int(fade * SR)
    y[-n:] *= np.linspace(1, 0, n)
    m = np.abs(y).max()
    return y * (peak / m) if m > 0 else y


# ─── recipes ────────────────────────────────────────────────────────────────────────────────────────────────────────
def hit_wood(rng):
    n = int(0.55 * SR)
    y = np.zeros(n)
    y += bp_noise(rng, n, 900, 9000) * env_exp(n, 0.0035) * 1.0                      # the crack of the entry
    base = rng.uniform(0.85, 1.2)
    fr = np.array([170, 390, 720, 1150, 1800, 2600]) * base * rng.uniform(0.92, 1.08, 6)
    body = modes(rng, n, fr, rng.uniform(0.06, 0.18, 6), [1.0, 0.8, 0.6, 0.45, 0.3, 0.2])
    y += excite(body, 0.0004) * 2.5
    y += lp(rng.standard_normal(n), 260) * env_exp(n, 0.022) * 0.9                   # thump of the member
    clicks(rng, y, rng.integers(6, 15), 0.001, 0.05, 2000, 7000, 0.35)              # splinters
    return finish(y)


def hit_sheet(rng):
    n = int(1.6 * SR)
    y = np.zeros(n)
    y += bp_noise(rng, n, 1500, 14000) * env_exp(n, 0.0018) * 1.2                     # punch-through
    # thin plate: inharmonic modes ~ (m^2 + n^2), the higher ones die faster
    f1 = rng.uniform(95, 170)
    ks = sorted({(a * a + b * b) for a in range(1, 7) for b in range(1, 7)})[: 22]
    fr = np.array(ks, float) / ks[0] * f1 * 2.2 * rng.uniform(0.97, 1.03, len(ks))
    fr = fr[fr < 7000]
    t60 = np.clip(1.4 * (300.0 / fr) ** 0.35, 0.18, 1.5) * rng.uniform(0.7, 1.2, len(fr))
    amps = rng.uniform(0.3, 1.0, len(fr)) * (fr / 300.0) ** -0.25
    y += excite(modes(rng, n, fr, t60, amps), 0.00012) * 1.4
    y += modes(rng, n, [f1], [0.16], [1.0]) * 0.35                                   # hollow drum / box cavity
    return finish(y)


def hit_concrete(rng, stone=False):
    n = int(0.9 * SR)
    y = np.zeros(n)
    y += bp_noise(rng, n, 400 if not stone else 900, 12000) * env_exp(n, 0.0028 if not stone else 0.002) * 1.0
    y += lp(rng.standard_normal(n), 380) * env_exp(n, 0.03) * (0.7 if not stone else 0.4)
    if stone:
        fr = rng.uniform(1300, 5200, 6)
        y += excite(modes(rng, n, fr, rng.uniform(0.012, 0.04, 6), rng.uniform(0.4, 1.0, 6)), 0.00015) * 2.0
    # chips and grit coming down
    clatter(rng, y, rng.integers(25, 55) if not stone else rng.integers(10, 25), 0.03, 0.12, 1800, 7500, 0.003, 0.012, 0.18, decay_t=0.35)
    y += bp_noise(rng, n, 3000, 11000) * env_exp(n, 0.07) * 0.12                      # powder hiss
    return finish(y)


def hit_glass(rng):
    n = int(1.3 * SR)
    y = np.zeros(n)
    y += bp_noise(rng, n, 1200, 15000) * env_exp(n, 0.002) * 1.0
    fr = rng.uniform(1800, 9000, 8)
    y += excite(modes(rng, n, fr, rng.uniform(0.06, 0.28, 8), rng.uniform(0.3, 1.0, 8)), 0.0001) * 1.2
    clatter(rng, y, rng.integers(18, 40), 0.06, 0.25, 3000, 11000, 0.015, 0.06, 0.35, decay_t=0.6, cluster=(0.42, 0.08, 0.5))
    return finish(y)


def break_glass(rng):
    n = int(2.8 * SR)
    y = np.zeros(n)
    y += bp_noise(rng, n, 250, 15000) * env_exp(n, 0.035) * 0.9                        # the pane lets go
    y += bp_noise(rng, n, 1500, 15000) * env_exp(n, 0.003) * 1.0
    fr = rng.uniform(1500, 9000, 12)
    y += excite(modes(rng, n, fr, rng.uniform(0.08, 0.3, 12), rng.uniform(0.3, 1.0, 12)), 0.0001) * 0.8
    # shards hit the ground ~0.3-0.6 s later and skitter
    clatter(rng, y, rng.integers(90, 150), 0.05, 0.5, 2500, 11000, 0.012, 0.07, 0.4, decay_t=1.2, cluster=(0.45, 0.12, 0.55))
    return finish(y)


def tinkle(rng):
    n = int(0.9 * SR)
    y = np.zeros(n)
    clatter(rng, y, rng.integers(12, 25), 0.0, 0.18, 3500, 11000, 0.015, 0.06, 1.0, decay_t=0.5)
    return finish(y, peak=0.5)


def hit_ceramic(rng):
    n = int(0.9 * SR)
    y = np.zeros(n)
    y += bp_noise(rng, n, 900, 13000) * env_exp(n, 0.0022) * 1.0
    fr = rng.uniform(1200, 6000, 7)
    y += excite(modes(rng, n, fr, rng.uniform(0.04, 0.18, 7), rng.uniform(0.3, 1.0, 7)), 0.00012) * 1.3
    clatter(rng, y, rng.integers(10, 22), 0.05, 0.2, 1500, 6000, 0.015, 0.05, 0.35, decay_t=0.5, cluster=(0.35, 0.07, 0.5))
    return finish(y)


def break_ceramic(rng):
    n = int(1.8 * SR)
    y = np.zeros(n)
    y += bp_noise(rng, n, 500, 13000) * env_exp(n, 0.02) * 0.8
    y += bp_noise(rng, n, 1500, 14000) * env_exp(n, 0.0025) * 1.0
    y += excite(modes(rng, n, rng.uniform(1000, 5500, 9), rng.uniform(0.05, 0.2, 9), rng.uniform(0.3, 1.0, 9)), 0.00012) * 0.9
    clatter(rng, y, rng.integers(50, 85), 0.04, 0.35, 1200, 6500, 0.015, 0.06, 0.45, decay_t=0.8, cluster=(0.4, 0.1, 0.5))
    return finish(y)


def hit_plastic(rng):
    n = int(0.45 * SR)
    y = np.zeros(n)
    y += bp_noise(rng, n, 1000, 10000) * env_exp(n, 0.0015) * 0.8
    fr = np.array([380, 720, 1150, 1650]) * rng.uniform(0.8, 1.25) * rng.uniform(0.9, 1.1, 4)
    y += excite(modes(rng, n, fr, rng.uniform(0.02, 0.06, 4), [1.0, 0.7, 0.5, 0.3]), 0.0004) * 2.2
    y += modes(rng, n, [rng.uniform(150, 280)], [0.08], [1.0]) * 0.5                  # hollow body
    return finish(y)


def break_plastic(rng):
    n = int(1.0 * SR)
    y = np.zeros(n)
    clicks(rng, y, rng.integers(3, 7), 0.0, 0.06, 1200, 9000, 1.0, width=0.002)       # it cracks
    y += excite(modes(rng, n, rng.uniform(400, 1600, 4), rng.uniform(0.02, 0.05, 4), [1, .7, .5, .3]), 0.0004) * 1.5
    clatter(rng, y, rng.integers(10, 20), 0.08, 0.2, 600, 2500, 0.01, 0.03, 0.4, decay_t=0.5, nmodes=1)
    return finish(y)


def hit_rubber(rng):
    n = int(0.4 * SR)
    y = np.zeros(n)
    y += lp(rng.standard_normal(n), 500) * env_exp(n, 0.018) * 1.0
    y += modes(rng, n, [rng.uniform(110, 220), rng.uniform(300, 500)], [0.05, 0.03], [1.0, 0.4]) * 0.6
    y += bp_noise(rng, n, 1500, 6000) * env_exp(n, 0.0012) * 0.25
    return finish(y)


def hit_sand(rng):
    n = int(0.7 * SR)
    y = np.zeros(n)
    y += lp(rng.standard_normal(n), 320) * env_exp(n, 0.035) * 1.0                     # muffled thump of the bag
    y += bp_noise(rng, n, 2000, 8000) * env_exp(n, 0.12, attack=0.004) * 0.22           # sand spray
    y += bp_noise(rng, n, 2000, 7000) * env_exp(n, 0.0015) * 0.35                       # jute / fabric snap
    return finish(y)


def hit_fabric(rng):
    n = int(0.4 * SR)
    y = np.zeros(n)
    y += bp_noise(rng, n, 800, 8000) * env_exp(n, 0.003) * 1.0
    y += lp(rng.standard_normal(n), 800) * env_exp(n, 0.04, attack=0.003) * 0.6        # flap
    return finish(y)


def hit_paper(rng):
    n = int(0.45 * SR)
    y = np.zeros(n)
    y += bp_noise(rng, n, 1000, 9000) * env_exp(n, 0.0022) * 1.0
    clicks(rng, y, rng.integers(8, 16), 0.002, 0.05, 2000, 7000, 0.3, width=0.001)
    y += bp_noise(rng, n, 100, 600) * env_exp(n, 0.016) * 0.7
    return finish(y)


def air_hiss(rng):
    d = 3.6
    n = int(d * SR)
    t = T(d)
    tau = rng.uniform(0.9, 1.4)
    x = bp_noise(rng, n, 1500, 9000) * 0.8 + bp_noise(rng, n, 400, 1500) * 0.25
    am = 1.0 + 0.12 * np.sin(2 * np.pi * rng.uniform(20, 35) * t)
    e = np.minimum(1, t / 0.008) * np.exp(-t / tau)
    y = x * e * am
    return finish(y, peak=0.6)


def sand_pour(rng):
    d = 4.0
    n = int(d * SR)
    t = T(d)
    dens = np.exp(-t / rng.uniform(1.2, 1.8))
    x = bp_noise(rng, n, 1800, 9000)
    gate = lp(np.abs(rng.standard_normal(n)) ** 3, 60)                                    # grains arrive in bursts
    y = x * gate * dens * np.minimum(1, t / 0.05)
    y += lp(rng.standard_normal(n), 300) * dens * 0.15
    return finish(y, peak=0.45)


def break_concrete(rng):
    n = int(2.2 * SR)
    y = np.zeros(n)
    y += bp_noise(rng, n, 300, 12000) * env_exp(n, 0.004) * 1.0
    y += lp(rng.standard_normal(n), 220) * env_exp(n, 0.09) * 1.1                       # the slab drops
    clatter(rng, y, rng.integers(60, 110), 0.05, 0.35, 1500, 7000, 0.003, 0.012, 0.3, decay_t=0.9)
    clatter(rng, y, rng.integers(20, 40), 0.08, 0.4, 500, 2200, 0.01, 0.04, 0.45, decay_t=0.9, nmodes=1)
    for _ in range(rng.integers(3, 7)):                                                    # chunks thud down
        m = int(0.12 * SR)
        place(y, lp(rng.standard_normal(m), 260) * env_exp(m, 0.02), rng.uniform(0.15, 0.9), rng.uniform(0.3, 0.7))
    y += bp_noise(rng, n, 2500, 10000) * env_exp(n, 0.4, attack=0.02) * 0.08
    return finish(y)


def break_wood(rng):
    n = int(1.3 * SR)
    y = np.zeros(n)
    t0 = 0.0
    for _ in range(rng.integers(6, 14)):                                                   # fibres let go one after another
        t0 += rng.exponential(0.012)
        m = int(0.004 * SR)
        place(y, bp_noise(rng, m + 50, 900, 8000)[:m] * env_exp(m, 0.0012), t0, rng.uniform(0.4, 1.0))
    fr = np.array([140, 330, 610, 980, 1500]) * rng.uniform(0.8, 1.2)
    y += excite(modes(rng, n, fr, rng.uniform(0.05, 0.14, 5), [1, .8, .55, .4, .25]), 0.0005) * 1.6
    k = modes(rng, int(0.3 * SR), fr * rng.uniform(1.2, 1.6), rng.uniform(0.03, 0.08, 5), [1, .8, .55, .4, .25])
    place(y, excite(k, 0.0006), rng.uniform(0.35, 0.7), 0.5)                               # the piece lands
    return finish(y)


def break_metal(rng):
    n = int(1.6 * SR)
    y = np.zeros(n)
    y += bp_noise(rng, n, 1000, 6000) * env_exp(n, 0.06, attack=0.01) * 0.35             # tearing / scraping
    fr = rng.uniform(300, 4500, 14)
    y += excite(modes(rng, n, fr, rng.uniform(0.2, 0.8, 14), rng.uniform(0.3, 1.0, 14)), 0.0002) * 1.0
    k = modes(rng, int(0.8 * SR), rng.uniform(400, 4000, 10), rng.uniform(0.15, 0.5, 10), rng.uniform(0.3, 1.0, 10))
    place(y, excite(k, 0.0002), rng.uniform(0.3, 0.6), 0.7)                                # clank on landing
    return finish(y)


def break_soft(rng):
    n = int(1.6 * SR)
    y = np.zeros(n)
    y += lp(rng.standard_normal(n), 300) * env_exp(n, 0.05) * 1.0
    y += bp_noise(rng, n, 1500, 8000) * env_exp(n, 0.4, attack=0.02) * 0.25
    return finish(y)


def deb(rng, kind):
    if kind == "stone":
        n = int(0.32 * SR); y = np.zeros(n)
        y += excite(modes(rng, n, rng.uniform(1200, 4500, 4), rng.uniform(0.012, 0.035, 4), rng.uniform(0.4, 1.0, 4)), 0.00015) * 2.0
        y += lp(rng.standard_normal(n), 300) * env_exp(n, 0.01) * 0.6
        clatter(rng, y, rng.integers(0, 4), 0.02, 0.05, 2000, 7000, 0.003, 0.01, 0.25)
        return finish(y, peak=0.55)
    if kind == "wood":
        n = int(0.3 * SR); y = np.zeros(n)
        fr = np.array([260, 520, 880, 1250]) * rng.uniform(0.8, 1.3)
        y += excite(modes(rng, n, fr, rng.uniform(0.03, 0.07, 4), [1, .7, .5, .3]), 0.0004) * 2.0
        y += bp_noise(rng, n, 1500, 6000) * env_exp(n, 0.001) * 0.3
        return finish(y, peak=0.55)
    if kind == "metal":
        n = int(0.9 * SR); y = np.zeros(n)
        fr = rng.uniform(400, 5000, 10)
        y += excite(modes(rng, n, fr, rng.uniform(0.15, 0.6, 10), rng.uniform(0.3, 1.0, 10)), 0.00015) * 1.0
        return finish(y, peak=0.55)
    if kind == "glass":
        n = int(0.4 * SR); y = np.zeros(n)
        y += excite(modes(rng, n, rng.uniform(2500, 8000, 3), rng.uniform(0.03, 0.12, 3), [1, .6, .4]), 0.0001) * 1.0
        clatter(rng, y, rng.integers(2, 6), 0.01, 0.06, 3500, 10000, 0.01, 0.04, 0.5)
        return finish(y, peak=0.5)
    if kind == "ceramic":
        n = int(0.35 * SR); y = np.zeros(n)
        y += excite(modes(rng, n, rng.uniform(1500, 5000, 4), rng.uniform(0.03, 0.08, 4), [1, .7, .5, .3]), 0.00012) * 1.0
        return finish(y, peak=0.5)
    if kind == "plastic":
        n = int(0.25 * SR); y = np.zeros(n)
        y += excite(modes(rng, n, rng.uniform(500, 1800, 3), rng.uniform(0.015, 0.03, 3), [1, .6, .4]), 0.0005) * 1.5
        return finish(y, peak=0.5)
    if kind == "rubber":
        n = int(0.25 * SR); y = np.zeros(n)
        y += lp(rng.standard_normal(n), 400) * env_exp(n, 0.012) + modes(rng, n, [rng.uniform(140, 300)], [0.03], [0.5])
        return finish(y, peak=0.5)
    n = int(0.3 * SR); y = np.zeros(n)                                                    # soft
    y += lp(rng.standard_normal(n), 450) * env_exp(n, 0.022) + bp_noise(rng, n, 1000, 4000) * env_exp(n, 0.004) * 0.2
    return finish(y, peak=0.5)


BANK = {
    "hit_wood": hit_wood, "hit_sheet": hit_sheet, "hit_concrete": lambda r: hit_concrete(r, False), "hit_stone": lambda r: hit_concrete(r, True),
    "hit_glass": hit_glass, "hit_ceramic": hit_ceramic, "hit_plastic": hit_plastic, "hit_rubber": hit_rubber, "hit_sand": hit_sand,
    "hit_fabric": hit_fabric, "hit_paper": hit_paper,
    "break_concrete": break_concrete, "break_wood": break_wood, "break_metal": break_metal, "break_glass": break_glass,
    "break_ceramic": break_ceramic, "break_plastic": break_plastic, "break_soft": break_soft,
    "air_hiss": air_hiss, "sand_pour": sand_pour, "tinkle": tinkle,
}
for _k in ("stone", "wood", "metal", "glass", "ceramic", "plastic", "rubber", "soft"):
    BANK["deb_" + _k] = (lambda k: (lambda r: deb(r, k)))(_k)


def write_wav(path, y):
    import wave
    d = np.clip(y, -1, 1)
    pcm = (d * 32767).astype("<i2").tobytes()
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(pcm)


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    spectro = "--spectro" in sys.argv
    variants = 4
    rows = []
    for name, fn in BANK.items():
        for v in range(1, variants + 1):
            rng = np.random.default_rng(zlib.crc32(name.encode()) % 100000 * 10 + v)
            y = fn(rng)
            write_wav(os.path.join(out, "dest_%s_%d.wav" % (name, v)), y)
            f, P = signal.welch(y, SR, nperseg=2048)
            cen = float((f * P).sum() / P.sum())
            rows.append((name, v, len(y) / SR, cen, float(np.sqrt(np.mean(y[: int(0.3 * SR)] ** 2)))))
            if spectro and v == 1:
                rows[-1] = rows[-1] + (y,)
    for r in rows:
        print("%-16s %d  dur %.2f s  centroid %6.0f Hz  rms300 %.3f" % r[:5])
    if spectro:
        from PIL import Image, ImageDraw
        tiles = []
        for r in rows:
            if len(r) < 6:
                continue
            y = r[5]
            f, t, S = signal.spectrogram(y, SR, nperseg=512, noverlap=384)
            S = 10 * np.log10(S + 1e-12)
            S = np.clip((S - S.max() + 80) / 80, 0, 1)[::-1]
            im = Image.fromarray((S * 255).astype(np.uint8)).resize((360, 160))
            canvas = Image.new("L", (360, 180), 0)
            canvas.paste(im, (0, 20))
            ImageDraw.Draw(canvas).text((4, 3), "%s %.2fs" % (r[0], r[2]), fill=255)
            tiles.append(canvas)
        cols = 5
        W = Image.new("L", (cols * 364, ((len(tiles) + cols - 1) // cols) * 184), 30)
        for i, tl in enumerate(tiles):
            W.paste(tl, ((i % cols) * 364, (i // cols) * 184))
        W.save(os.path.join(out, "_spectrograms.png"))
        print(os.path.join(out, "_spectrograms.png"))


if __name__ == "__main__":
    main()
