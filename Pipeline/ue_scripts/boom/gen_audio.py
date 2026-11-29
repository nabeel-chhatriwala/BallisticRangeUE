# BOOM agent: explosion / watermelon / jar sounds for /Game/BRBoom/Audio, built from CC0 Freesound recordings
# (previews, downloaded to ~/.cache/ue_destruction/boom/audio_src) + layered synthesis.
#   CC0 sources: 530162 + 530163 (wyskoj: real Tannerite charges set off by an AR-15), 734099 + 752629 (modusmogulu:
#   oxyhydrogen detonation crack, grenade in an open field), 613560 (Garuda1982: small explosion far away),
#   475780 (big blast in an open mine), 207805 (DaleT92: arrow into a melon), 739188 / 739184 (MaddieCooper: watermelon
#   smashed with an axe), 437312 (foxgirl: melon explosion), 495117 / 495118 (nebulasnails: wet splats).
#   ~/ai-video/venv/bin/python -I /mnt/c/Users/confido_employee/ue_scripts/boom/gen_audio.py
import os
import numpy as np
import scipy.io.wavfile as wf
import scipy.signal as ss

SRC = os.path.expanduser("~/.cache/ue_destruction/boom/audio_src")
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "audio")
os.makedirs(OUT, exist_ok=True)
SR = 48000
rng = np.random.default_rng(11)


def load(i):
    sr, x = wf.read(os.path.join(SRC, "fs_%s.wav" % i))
    x = x.astype(np.float32) / 32768.0
    if x.ndim > 1:
        x = x.mean(1)
    assert sr == SR
    return x


def seg(x, t0, t1):
    return x[int(t0 * SR):int(t1 * SR)].copy()


def fade(x, fi=0.002, fo=0.3):
    n = len(x)
    a = int(fi * SR); b = int(fo * SR)
    if a > 0:
        x[:a] *= np.linspace(0, 1, a)
    if b > 0 and b < n:
        x[-b:] *= np.linspace(1, 0, b) ** 2
    return x


def lp(x, f, order=4):
    sos = ss.butter(order, f, "low", fs=SR, output="sos")
    return ss.sosfilt(sos, x)


def hp(x, f, order=2):
    sos = ss.butter(order, f, "high", fs=SR, output="sos")
    return ss.sosfilt(sos, x)


def bp(x, f0, f1, order=2):
    sos = ss.butter(order, [f0, f1], "band", fs=SR, output="sos")
    return ss.sosfilt(sos, x)


def mix(*parts, n=None):
    n = n or max(len(p) + int(o * SR) for p, o, g in parts)
    y = np.zeros(n, np.float32)
    for p, o, g in parts:
        s = int(o * SR)
        m = min(len(p), n - s)
        y[s:s + m] += p[:m] * g
    return y


def norm(x, peak_db=-1.0):
    return x / (np.abs(x).max() + 1e-9) * 10 ** (peak_db / 20)


def soft_clip(x, drive=1.5):
    return np.tanh(x * drive) / np.tanh(drive)


def save(x, name):
    x = norm(x)
    wf.write(os.path.join(OUT, name + ".wav"), SR, (np.clip(x, -1, 1) * 32767).astype(np.int16))
    print("%-22s %.2f s" % (name, len(x) / SR))


def friedlander(dur, td, a=1.8, f_lp=None):
    """Blast overpressure pulse (positive phase td s, negative phase after) - the 'thump' of the arriving front."""
    t = np.arange(int(dur * SR)) / SR
    p = (1 - t / td) * np.exp(-a * t / td)
    y = p.astype(np.float32)
    if f_lp:
        y = lp(y, f_lp, 2)
    return y


def rumble(dur, f, decay, seed):
    r = np.random.default_rng(seed)
    n = r.standard_normal(int(dur * SR)).astype(np.float32)
    n = lp(n, f, 4)
    t = np.arange(len(n)) / SR
    env = np.exp(-t / decay) * (1 - np.exp(-t / 0.02))
    am = 1 + 0.35 * lp(r.standard_normal(len(n)), 4, 2) * 30
    return n * env * np.clip(am, 0.2, 2.0)


def echo(x, taps):
    """taps: (delay s, gain, lowpass Hz)."""
    parts = [(x, 0, 1.0)]
    for d, g, f in taps:
        parts.append((lp(x, f, 2).astype(np.float32), d, g))
    return mix(*parts)


def explosions():
    crack = seg(load("734099"), 0.0, 0.06)
    crack = fade(crack, 0.0005, 0.03)
    t1 = seg(load("530162"), 0.0, 4.2)
    t2 = seg(load("530163"), 0.0, 5.0)
    gr = seg(load("752629"), 0.0, 4.0)
    sub1 = friedlander(0.6, 0.012, 1.4, 160)
    for k, (body, g) in enumerate(((t1, 1.0), (t2, 1.0), (gr, 1.2))):
        b = fade(body.copy(), 0.001, 0.8)
        y = mix((crack, 0.0, 0.8), (b, 0.004, g), (sub1, 0.0, 2.2), (rumble(3.5, 140, 0.9, 30 + k), 0.01, 0.35))
        y = soft_clip(norm(y, 0), 1.6)
        save(fade(y, 0.0005, 0.5), "SW_boom_near_%d" % (k + 1))
    # far: the distant recording + low-passed bodies with berm / tree-line echoes and a long rumble
    far = seg(load("613560"), 5.45, 11.0)
    far = fade(far, 0.001, 1.0)
    save(mix((far, 0, 1.0), (rumble(5.0, 110, 1.6, 40), 0.0, 0.25)), "SW_boom_far_1")
    for k, body in enumerate((t1, t2)):
        b = lp(body, 900, 4).astype(np.float32)
        b = mix((b, 0, 1.0), (friedlander(0.8, 0.03, 1.2, 120), 0.0, 1.4), (rumble(5.5, 120, 1.8, 50 + k), 0.02, 0.5))
        b = echo(b, [(0.42 + 0.1 * k, 0.35, 600), (0.95, 0.22, 400), (1.7 + 0.2 * k, 0.14, 300)])
        save(fade(b, 0.002, 1.2), "SW_boom_far_%d" % (k + 2))
    # big charge (10 lb): deeper body - the mine blast onset + layered near recording, long roll
    mine = seg(load("475780"), 0.0, 7.5)
    mine = fade(lp(mine, 2500, 2).astype(np.float32), 0.001, 2.0)
    y = mix((crack, 0, 0.6), (t2, 0.003, 0.9), (mine, 0.0, 1.0), (friedlander(1.0, 0.025, 1.3, 100), 0.0, 3.0), (rumble(7.0, 90, 2.5, 60), 0.01, 0.6))
    save(fade(soft_clip(norm(y, 0), 1.8), 0.0005, 1.5), "SW_boom_big_1")


def melons():
    x = load("207805")
    env = np.sqrt(np.convolve(x * x, np.ones(480) / 480, "same"))
    # onsets of the arrow hits
    db = 20 * np.log10(env + 1e-9)
    ons = []
    i = 0
    while i < len(db):
        if db[i] > db.max() - 20 and (not ons or i - ons[-1] > SR * 0.6):
            ons.append(i); i += int(SR * 0.6)
        else:
            i += 48
    hits = []
    for o in ons:
        s = seg(x, max(0, o / SR - 0.01), o / SR + 0.55)
        hits.append((np.abs(s).max(), s))
    hits.sort(key=lambda h: -h[0])
    wet1 = load("495118"); wet2 = load("495117")
    sq = load("739184")
    for k, (pk, h) in enumerate(hits[:4]):
        h = fade(h, 0.001, 0.15)
        w = (wet1 if k % 2 == 0 else wet2)
        y = mix((h, 0.0, 1.0), (hp(w, 300).astype(np.float32), 0.012, 0.35))
        save(y, "SW_melon_hit_%d" % (k + 1))
    boomm = load("437312")
    axe = load("739188")
    a_ons = [1.54, 1.83]
    crack = fade(seg(load("734099"), 0.0, 0.03), 0.0003, 0.02)
    for k in range(3):
        parts = [(hits[k % len(hits)][1] * 0.8, 0.0, 1.0), (crack, 0.0, 0.25)]
        if k == 0:
            parts.append((boomm, 0.005, 1.1))
        elif k == 1:
            parts += [(sq, 0.004, 1.4), (wet1, 0.02, 0.9)]
        else:
            parts += [(fade(seg(axe, a_ons[0] - 0.02, a_ons[0] + 0.7), 0.001, 0.2), 0.004, 2.5), (wet2, 0.03, 0.8)]
        parts.append((rumble(0.6, 300, 0.12, 70 + k), 0.0, 0.25))
        save(fade(mix(*parts), 0.0005, 0.25), "SW_melon_burst_%d" % (k + 1))
    for k, w in enumerate((wet1, wet2, fade(seg(axe, a_ons[1] - 0.01, a_ons[1] + 0.35), 0.001, 0.1), sq)):
        save(fade(hp(w, 150).astype(np.float32), 0.001, 0.08), "SW_splat_land_%d" % (k + 1))


def synth():
    # 9 mm into a binary-target jar: plastic knock + powder hiss trickling out
    for k in range(2):
        r = np.random.default_rng(80 + k)
        n = int(0.9 * SR); t = np.arange(n) / SR
        knock = bp(r.standard_normal(n), 700, 4000) * np.exp(-t / 0.012)
        tone = np.sin(2 * np.pi * (380 + 60 * k) * t) * np.exp(-t / 0.035) * 0.6
        hiss = bp(r.standard_normal(n), 2500, 9000) * np.exp(-t / 0.35) * (1 - np.exp(-t / 0.05)) * 0.12
        save(fade((knock + tone + hiss).astype(np.float32), 0.0003, 0.2), "SW_jar_hit_%d" % (k + 1))
    # dirt / debris raining down after a blast: clicks and small thuds, density decaying
    for k in range(2):
        r = np.random.default_rng(90 + k)
        n = int(3.0 * SR); y = np.zeros(n, np.float32)
        tt = np.cumsum(r.exponential(0.012, 600)) + 0.25
        for ti in tt:
            if ti > 2.8:
                break
            if r.random() > np.exp(-ti / 0.9):
                continue
            L = int(r.uniform(0.004, 0.03) * SR); s = int(ti * SR)
            if s + L >= n:
                continue
            g = r.uniform(0.1, 1.0) ** 2
            e = np.exp(-np.arange(L) / (L / 4))
            c = (bp(r.standard_normal(L), r.uniform(600, 2500), r.uniform(3000, 9000)) if r.random() < 0.8 else lp(r.standard_normal(L), 400)) * e * g
            y[s:s + L] += c.astype(np.float32)
        save(fade(y, 0.001, 0.5), "SW_debris_rain_%d" % (k + 1))


if __name__ == "__main__":
    explosions(); melons(); synth()
