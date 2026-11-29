# LAKE: procedural water sounds (run in WSL: ~/ai-video/venv/bin/python -I gen_audio.py) -> ue_scripts/lake/audio/*.wav
# Physical ingredients: impact slap (broadband transient), spray hiss (band-passed noise), cavity-collapse / bubble
# "bloops" (Minnaert resonance f = 3.26 m*Hz / radius, damped sine with an upward chirp), droplet fall-back patter
# (tiny bubble pings), ricochet whine (tumbling bullet: FM sweep with flutter), explosion column (low thump, roar,
# long rain), wading slosh.
import os
import numpy as np
from scipy import signal
import wave

SR = 48000
OUT = '/mnt/c/Users/confido_employee/ue_scripts/lake/audio/'
os.makedirs(OUT, exist_ok=True)


def bp(x, lo, hi, order=2):
    b, a = signal.butter(order, [lo / (SR / 2), min(hi / (SR / 2), 0.99)], 'band')
    return signal.lfilter(b, a, x)


def lp(x, f, order=2):
    b, a = signal.butter(order, f / (SR / 2), 'low')
    return signal.lfilter(b, a, x)


def hp(x, f, order=2):
    b, a = signal.butter(order, f / (SR / 2), 'high')
    return signal.lfilter(b, a, x)


def env(n, attack, decay):
    t = np.arange(n) / SR
    return np.minimum(t / max(attack, 1e-4), 1.0) * np.exp(-t / decay)


def bubble(r, t0, f0, amp, dur, chirp=0.25):
    """damped sine: Minnaert bubble, frequency rising a little as it nears the surface"""
    n = int(dur * SR)
    t = np.arange(n) / SR
    f = f0 * (1 + chirp * t / dur)
    ph = 2 * np.pi * np.cumsum(f) / SR
    d = dur / 4.0
    y = np.sin(ph) * np.exp(-t / d) * amp
    out = np.zeros(int((t0 + dur) * SR) + 1)
    out[int(t0 * SR):int(t0 * SR) + n] += y
    return out


def mix(*parts):
    n = max(len(p) for p in parts)
    y = np.zeros(n)
    for p in parts:
        y[:len(p)] += p
    return y


def patter(r, t0, t1, rate, f_lo, f_hi, amp):
    """droplets falling back: little splash ticks + small bubble pings"""
    y = np.zeros(int(t1 * SR) + SR // 2)
    n = r.poisson(rate * (t1 - t0))
    for _ in range(n):
        t = r.uniform(t0, t1)
        # density thins out over time
        if r.random() > np.exp(-(t - t0) / max(t1 - t0, 1e-3) * 1.2):
            continue
        a = amp * r.uniform(0.2, 1.0)
        tick = bp(r.normal(size=int(0.004 * SR)), 2000, 9000) * np.hanning(int(0.004 * SR)) * a
        i = int(t * SR)
        y[i:i + len(tick)] += tick
        if r.random() < 0.5:
            b = bubble(r, t, r.uniform(f_lo, f_hi), a * 0.6, r.uniform(0.015, 0.04), 0.4)
            y[:len(b)] += b[:len(y)]
    return y


def finish(y, name, gain_db=-1.0):
    y = hp(y, 30)
    y = y / (np.max(np.abs(y)) + 1e-9) * 10 ** (gain_db / 20)
    fade = np.linspace(1, 0, int(0.02 * SR))
    y[-len(fade):] *= fade
    with wave.open(OUT + name + '.wav', 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR)
        w.writeframes((y * 32767).astype(np.int16).tobytes())
    print(name, '%.2f s' % (len(y) / SR))


def splash_bullet(i):
    r = np.random.default_rng(10 + i)
    n = int(1.1 * SR)
    noise = r.normal(size=n)
    slap = bp(noise, 600, 9000) * env(n, 0.0005, 0.012) * 1.0
    hiss = bp(noise, 1500, 7000) * env(n, 0.003, 0.06) * 0.35
    cav = bubble(r, r.uniform(0.035, 0.07), r.uniform(380, 700), 0.55, r.uniform(0.05, 0.09), 0.6)
    pat = patter(r, 0.12, r.uniform(0.6, 0.9), 70, 900, 2600, 0.12)
    return mix(slap, hiss, cav, pat)


def splash_heavy(i):
    r = np.random.default_rng(30 + i)
    n = int(1.8 * SR)
    noise = r.normal(size=n)
    thump = lp(noise, 300) * env(n, 0.001, 0.05) * 1.6
    slap = bp(noise, 400, 8000) * env(n, 0.0008, 0.03) * 1.0
    hiss = bp(noise, 900, 6000) * env(n, 0.01, 0.18) * 0.45
    cav = bubble(r, r.uniform(0.06, 0.1), r.uniform(150, 280), 0.8, 0.16, 0.7)
    pat = patter(r, 0.25, 1.5, 120, 500, 2000, 0.16)
    return mix(thump, slap, hiss, cav, pat)


def splash_object(i):
    r = np.random.default_rng(50 + i)
    n = int(1.2 * SR)
    noise = r.normal(size=n)
    slap = bp(noise, 300, 6000) * env(n, 0.001, 0.025) * 0.8
    cav = bubble(r, r.uniform(0.02, 0.05), r.uniform(220, 420), 0.9, 0.12, 0.5)
    hiss = bp(noise, 800, 5000) * env(n, 0.005, 0.1) * 0.3
    pat = patter(r, 0.15, 0.8, 60, 700, 2200, 0.1)
    return mix(slap, cav, hiss, pat)


def ricochet_water(i):
    r = np.random.default_rng(70 + i)
    n = int(0.9 * SR)
    t = np.arange(n) / SR
    noise = r.normal(size=n)
    slap = bp(noise, 800, 10000) * env(n, 0.0004, 0.01) * 1.0
    spray = bp(noise, 2000, 9000) * env(n, 0.002, 0.08) * 0.35
    # whine: tumbling bullet, FM sweep down with flutter, starting after the slap
    d = r.uniform(0.35, 0.6)
    f0, f1 = r.uniform(2600, 4200), r.uniform(900, 1700)
    f = f0 * (f1 / f0) ** np.clip(t / d, 0, 1)
    flutter = 1 + 0.06 * np.sin(2 * np.pi * r.uniform(28, 55) * t)
    ph = 2 * np.pi * np.cumsum(f * flutter) / SR
    am = (0.6 + 0.4 * np.sin(2 * np.pi * r.uniform(30, 60) * t + 1.0)) * np.clip((t - 0.01) / 0.02, 0, 1) * np.exp(-np.maximum(t - 0.05, 0) / (d * 0.55))
    whine = (np.sin(ph) + 0.3 * np.sin(2 * ph + 0.5)) * am * 0.45
    whine += bp(noise, 1500, 6000) * am * 0.12
    return mix(slap, spray, whine)


def splash_column(i):
    r = np.random.default_rng(90 + i)
    n = int(4.5 * SR)
    t = np.arange(n) / SR
    noise = r.normal(size=n)
    rumble = lp(noise, 120, 3) * env(n, 0.005, 0.35) * 2.5
    roar = bp(noise, 200, 3000) * env(n, 0.02, 0.5) * 0.8
    # the column falls back: a swelling rain hiss 0.6..3.5 s
    rain_env = np.exp(-((t - 1.5) / 1.1) ** 2) * (t > 0.4)
    rain = bp(noise, 1200, 9000) * rain_env * 0.5
    pat = patter(r, 0.5, 3.5, 900, 500, 2500, 0.25)
    return mix(rumble, roar, rain, pat)


def wade(i):
    r = np.random.default_rng(110 + i)
    n = int(0.7 * SR)
    t = np.arange(n) / SR
    noise = r.normal(size=n)
    swell = np.sin(np.pi * np.clip(t / r.uniform(0.35, 0.55), 0, 1)) ** 2
    slosh = lp(bp(noise, 150, 3000), 2500) * swell * 0.7
    gl = mix(*[bubble(r, r.uniform(0.05, 0.35), r.uniform(250, 900), 0.25, r.uniform(0.02, 0.05), 0.5) for _ in range(6)])
    return mix(slosh, gl)


for i in range(5):
    finish(splash_bullet(i), 'splash_bullet_%d' % (i + 1), -2.0)
for i in range(3):
    finish(splash_heavy(i), 'splash_heavy_%d' % (i + 1), -1.0)
for i in range(3):
    finish(splash_object(i), 'splash_object_%d' % (i + 1), -2.0)
for i in range(4):
    finish(ricochet_water(i), 'ricochet_water_%d' % (i + 1), -2.0)
for i in range(2):
    finish(splash_column(i), 'splash_column_%d' % (i + 1), -0.5)
for i in range(4):
    finish(wade(i), 'wade_%d' % (i + 1), -6.0)
