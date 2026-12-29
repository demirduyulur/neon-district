"""The instruments of the soundtrack: analog-style synthesizers, FM keys, a choir and a drum machine. All of them return stereo."""
from functools import lru_cache

import numpy as np

import dsp as d

SCALE = {"m": (0, 3, 7), "": (0, 4, 7), "5": (0, 7, 12), "sus4": (0, 5, 7), "sus2": (0, 2, 7), "7": (0, 4, 7, 10), "m7": (0, 3, 7, 10), "maj7": (0, 4, 7, 11), "m9": (0, 3, 7, 10, 14),
         "maj9": (0, 4, 7, 11, 14), "add9": (0, 4, 7, 14), "madd9": (0, 3, 7, 14), "6": (0, 4, 7, 9), "m6": (0, 3, 7, 9), "7sus4": (0, 5, 7, 10), "maj7#11": (0, 4, 7, 11, 18), "dim": (0, 3, 6), "7b9": (0, 4, 7, 10, 13)}
KEYS = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}


def key(name):
    """'Bb3' -> 58 (MIDI)"""
    return KEYS[name[0]] + name[1:].count("#") - name[1:].count("b") + 12 * (int(name[-1]) + 1)


def chord(name, octave=3):
    """'Bbmaj7' or 'F/C' -> (bass note, chord notes), as MIDI numbers. The bass note lies in octave 1."""
    name, _, under = name.partition("/")
    root = name[:2] if len(name) > 1 and name[1] in "#b" else name[0]
    base = key(root + str(octave))
    return key((under or root) + "1"), tuple(base + step for step in SCALE[name[len(root):]])


def near(notes, center=62):
    """Moves every note by octaves so that the chord stays close to center: chords then glide instead of jumping."""
    return tuple(sorted({n + 12 * round((center - n) / 12) for n in notes}))


# ---- Synthesizers ----

def stack(hz, n, rng, voices=7, spread=0.14, kind="saw", wide=0.9):
    """Several copies that are slightly out of tune, spread from left to right. spread: semitones. hz: number or curve"""
    out = np.zeros((n, 2))
    for v in range(voices):
        place = 0 if voices == 1 else v / (voices - 1) * 2 - 1
        off = 2 ** ((place * spread + rng.normal(0, 0.012)) / 12)
        # Neighbors in pitch sit on opposite sides, otherwise one ear would hear only the high ones.
        out += d.pan(d.osc(hz * off, n, kind, rng.random()), place * wide * (-1) ** v)
    return out / np.sqrt(voices)


def pad(notes, length, rng, cutoff=1400, bright=1.6, attack=1.2, release=2.5, voices=5, spread=0.13, kind="saw", swell=0.5, top=None):
    """A warm carpet. The filter opens by the factor bright until the middle of the chord (swell) and closes again."""
    n = d.seconds(length + release)
    t = d.times(n)
    x = np.zeros((n, 2))
    for k, m in enumerate(notes):
        x += stack(d.note(m), n, rng, voices, spread, kind) * (0.85 if k else 1)
    x /= np.sqrt(len(notes))
    move = cutoff * bright ** np.interp(t, (0, length * swell, length, length + release), (0, 1, 0.35, 0))
    x = d.moving(d.moving(x, move, 0.6), move * 1.3, 0.75)
    return x * d.adsr(n, attack, 1, 1, release * 0.8, length)[:, None]


def bass(m, length, rng, cutoff=260, sweep=5, decay=0.16, resonance=0.25, power=1.6, sub=0.6, kind="saw", accent=1.0, release=0.03):
    """One voice in the middle: two saws, a sub an octave below, and the ladder filter that snaps shut."""
    n = d.seconds(length + release)
    t = d.times(n)
    hz = d.note(m)
    x = d.osc(hz * 1.003, n, kind, rng.random()) + d.osc(hz * 0.997, n, kind, rng.random())
    x = x * 0.5 + sub * d.osc(hz, n, "sine", 0)
    x = d.ladder(x, cutoff * (1 + sweep * accent * np.exp(-t / decay)), resonance, power)
    x = x * d.adsr(n, 0.002, 0.3, 0.8, release, length)
    return np.stack((x, x), 1)


def pluck(m, length, rng, cutoff=700, sweep=6, decay=0.14, resonance=0.3, kind="saw", side=0.0, spread=0.07, release=0.12):
    """Short and glassy, for arpeggios"""
    n = d.seconds(length + release)
    t = d.times(n)
    hz = d.note(m)
    x = d.osc(hz * 2 ** (spread / 12), n, kind, rng.random()) + d.osc(hz * 2 ** (-spread / 12), n, kind, rng.random())
    x = d.ladder(x * 0.5, cutoff * (1 + sweep * np.exp(-t / decay)), resonance, 1.3)
    return d.pan(x * d.adsr(n, 0.002, decay * 2.2, 0.25, release, length), side)


def line(notes, rng, cutoff=1500, sweep=2.0, attack=0.04, glide=0.05, vibrato=0.16, spread=0.09, kind="saw", resonance=0.15, release=0.5, voices=3, wide=0.5, octave=0.0, open_time=0.35):
    """A melody on one voice that slides from note to note. notes: [(start, length, midi, loudness), ...] in seconds"""
    n = d.seconds(max(at + long for at, long, *_ in notes) + release + 0.05)
    t = d.times(n)
    target, level, move = np.zeros(n), np.zeros(n), np.zeros(n)
    for k, (at, long, m, loud) in enumerate(notes):
        a = d.seconds(at)
        b = d.seconds(notes[k + 1][0]) if k + 1 < len(notes) else n
        target[a:b] = m
        since = t[a:] - at
        shape = d.adsr(len(since), attack, 0.5, 0.82, release, long)
        level[a:] = np.maximum(level[a:] * (since > 0.0001) * np.exp(-since * 40), shape * loud) if k and notes[k - 1][0] + notes[k - 1][1] < at - 0.01 else np.maximum(np.where(since < 0.02, level[a:], 0), shape * loud)
        move[a:b] = (np.exp(-since[:b - a] / open_time) * loud + 0.25)
        # The hand starts to shake a little after the note began.
        target[a:b] += vibrato * np.sin(2 * np.pi * 5.3 * since[:b - a]) * np.clip((since[:b - a] - 0.25) / 0.6, 0, 1)
    target[:d.seconds(notes[0][0])] = notes[0][2]
    level = d.lowpass(level, 60, 1)
    hz = d.note(0) * 2 ** (d._follow(target, 1 - np.exp(-1 / (glide * d.SR)), 1 - np.exp(-1 / (glide * d.SR))) / 12)
    x = stack(hz, n, rng, voices, spread, kind, wide)
    if octave:
        x += stack(hz / 2, n, rng, 2, spread, "square", wide * 0.5) * octave
    curve = cutoff * (1 + sweep * d.lowpass(move, 40, 1))
    x = np.stack([d.ladder(x[:, c], curve, resonance, 1.1) for c in range(2)], 1)
    return x * level[:, None]


def keys(m, length, rng, loud=0.7, side=0.0, release=0.5):
    """An electric piano made of bent sines: soft body, a metal tine at the start"""
    n = d.seconds(length + release)
    t = d.times(n)
    hz = d.note(m)
    body = np.sin(2 * np.pi * hz * t + (0.4 + 1.5 * loud) * np.exp(-t / 0.35) * np.sin(2 * np.pi * hz * t))
    tine = np.sin(2 * np.pi * hz * t + 0.9 * loud * np.exp(-t / 0.09) * np.sin(2 * np.pi * hz * 14 * t)) * 0.35
    x = (body + tine) * np.exp(-t * (0.55 + hz / 900)) * d.adsr(n, 0.003, 0.1, 1, release * 0.7, length) * loud
    sway = 0.32 * np.sin(2 * np.pi * 4.6 * t)
    return d.pan(x, side + sway)


def bell(m, length, rng, loud=0.7, side=0.0, ratio=3.51):
    n = d.seconds(length)
    t = d.times(n)
    hz = d.note(m)
    x = np.sin(2 * np.pi * hz * t + 2.2 * loud * np.exp(-t * 4 / length) * np.sin(2 * np.pi * hz * ratio * t))
    x += 0.4 * np.sin(2 * np.pi * hz * 2.003 * t + 1.1 * loud * np.exp(-t * 8 / length) * np.sin(2 * np.pi * hz * ratio * 2 * t))
    return d.pan(x * d.fall(n, length, 0.003) * loud, side)


def choir(notes, length, rng, vowel="a", attack=1.0, release=2.0, voices=6):
    """Saws through the resonances of a mouth"""
    mouth = {"a": ((760, 1.0, 6), (1180, 0.6, 9), (2650, 0.28, 12), (3400, 0.16, 14)), "o": ((430, 1.0, 6), (820, 0.6, 9), (2550, 0.12, 12), (3300, 0.08, 14)), "u": ((330, 1.0, 6), (760, 0.35, 8), (2300, 0.06, 12), (3200, 0.04, 14))}[vowel]
    n = d.seconds(length + release)
    t = d.times(n)
    source = np.zeros((n, 2))
    for m in notes:
        shake = 2 ** (0.14 * np.sin(2 * np.pi * rng.uniform(4.6, 5.6) * t + rng.uniform(0, 6)) * np.clip(t / 1.5, 0, 1) / 12)
        source += stack(d.note(m) * shake, n, rng, voices, 0.2, "saw", 1.0)
    breath = np.stack([d.bandpass(rng.normal(size=n), 900, 6000, 1) for _ in range(2)], 1) * 0.25
    out = np.zeros((n, 2))
    for hz, gain, q in mouth:
        out += d.moving(source + breath, hz, q, "band") * gain
    return out / np.sqrt(len(notes)) * d.adsr(n, attack, 1, 1, release * 0.8, length)[:, None] * 2


def drone(m, length, rng, dark=220, motion=0.25, release=4.0):
    """A deep tone that never stands still"""
    n = d.seconds(length + release)
    x = stack(d.note(m), n, rng, 5, 0.1, "saw", 0.8) + stack(d.note(m) / 2, n, rng, 3, 0.05, "square", 0.3) * 0.7
    move = dark * 2 ** (0.9 * d.wander(n, motion, rng))
    x = np.stack([d.ladder(x[:, c], move, 0.45, 1.5) for c in range(2)], 1)
    return x * d.adsr(n, 3.0, 1, 1, release * 0.8, length)[:, None]


# ---- Drums ----

@lru_cache(None)
def kick(hard=1.0, low=47, length=0.34):
    n = d.seconds(length + 0.1)
    t = d.times(n)
    rng = d.dice("kick", hard)
    hz = low + 95 * hard * np.exp(-t / 0.028) + 420 * hard * np.exp(-t / 0.0045)
    x = np.sin(2 * np.pi * np.cumsum(hz) / d.SR) * np.minimum(np.exp(-(t - 0.07) / (length * 0.26)), 1) * d.fall(n, 30, 0.0006)
    x += d.bandpass(rng.normal(size=n), 1800, 7500) * d.fall(n, 0.014) * 0.55 * hard
    x = d.drive(x, 0.9 + 1.5 * hard)
    x = d.ends(d.highpass(x, 26), 0.0003, 0.05)
    return np.stack((x, x), 1)


@lru_cache(None)
def snare(gate=0.24, hard=1.0, tune=186):
    """The snare of the eighties: a big room that is cut off."""
    n = d.seconds(gate + 0.22)
    t = d.times(n)
    rng = d.dice("snare", gate, tune)
    hz = tune * (1 + 0.5 * np.exp(-t / 0.009))
    body = np.sin(2 * np.pi * np.cumsum(hz) / d.SR) * d.fall(n, 0.2) + 0.6 * np.sin(2 * np.pi * np.cumsum(hz * 1.78) / d.SR) * d.fall(n, 0.12)
    wires = np.stack([d.bandpass(rng.normal(size=n), 1500, 13000, 1) * d.fall(n, 0.19) for _ in range(2)], 1)
    x = body[:, None] * 0.9 + wires * 1.0
    if gate:
        wall = d.reverb(x, d.room(1.1, rng, 0.0, 0.75))[:n]
        x = x + wall * 1.15 * (1 / (1 + np.exp((t - gate) / 0.012)))[:, None]
    x = d.drive(x / np.abs(x).max(), 1.2 + 0.9 * hard)
    return d.ends(d.highpass(x, 110), 0.0003, 0.04)


@lru_cache(None)
def clap():
    n = d.seconds(0.32)
    rng = d.dice("clap")
    x = np.zeros((n, 2))
    for k, at in enumerate((0, 0.011, 0.021, 0.034)):
        m = n - d.seconds(at)
        hit = np.stack([d.bandpass(rng.normal(size=m), 900, 5200) for _ in range(2)], 1)
        x[d.seconds(at):] += hit * d.fall(m, 0.03 if k < 3 else 0.24)[:, None]
    return x / np.abs(x).max()


@lru_cache(None)
def hat(length=0.05, seed=0):
    n = d.seconds(length * 1.4 + 0.02)
    rng = d.dice("hat", length, seed)
    metal = sum(d.osc(hz * 1.41, n, "square", rng.random()) for hz in (205.3, 304.4, 369.6, 522.7, 800.0, 1101.0))
    x = np.stack([metal * 0.22 + rng.normal(size=n) * 0.5 for _ in range(2)], 1)
    x = d.highpass(d.highpass(x, 6800), 5200)
    return x / np.abs(x).max() * d.fall(n, length)[:, None]


@lru_cache(None)
def shaker(seed=0):
    n = d.seconds(0.11)
    rng = d.dice("shaker", seed)
    x = np.stack([d.bandpass(rng.normal(size=n), 4200, 11000) for _ in range(2)], 1)
    return x / np.abs(x).max() * (np.hanning(n) ** 1.6)[:, None]


@lru_cache(None)
def rim():
    n = d.seconds(0.14)
    t = d.times(n)
    x = np.sin(2 * np.pi * 1720 * t) * d.fall(n, 0.035) + np.sin(2 * np.pi * 512 * t) * d.fall(n, 0.05) * 0.8 + d.bandpass(d.dice("rim").normal(size=n), 1500, 6000) * d.fall(n, 0.01) * 0.5
    return np.stack((x, x), 1) / np.abs(x).max()


@lru_cache(None)
def tom(hz=110, side=0.0):
    n = d.seconds(0.6)
    t = d.times(n)
    rng = d.dice("tom", hz)
    x = np.sin(2 * np.pi * np.cumsum(hz * (1 + 0.7 * np.exp(-t / 0.035))) / d.SR) * d.fall(n, 0.42) + d.bandpass(rng.normal(size=n), 300, 4000) * d.fall(n, 0.05) * 0.35
    x = d.pan(d.drive(x / np.abs(x).max(), 1.6), side)
    wall = d.reverb(x, d.room(0.9, rng, 0.0, 0.5))[:n]
    return d.ends(x + wall * 0.55 * (1 / (1 + np.exp((t - 0.3) / 0.015)))[:, None], 0.0003, 0.05)


@lru_cache(None)
def cymbal(length=2.6, dark=1.0):
    n = d.seconds(length)
    rng = d.dice("cymbal", length)
    x = np.stack([rng.normal(size=n) for _ in range(2)], 1)
    t = d.times(n)
    ring = sum(np.sin(2 * np.pi * hz * t + rng.uniform(0, 6)) for hz in rng.uniform(2700, 9800, 26)) * 0.13
    x = d.highpass(x + ring[:, None], 2800 * dark)
    x = d.moving(x, 5000 + 10000 * np.exp(-t / (length * 0.3)), 0.7)
    return d.ends(x / np.abs(x).max() * d.fall(n, length * 1.25, 0.001)[:, None], 0.0002, length * 0.3)


def riser(length, rng, low=300, high=9000, tone=None):
    """Noise that climbs into the next part"""
    n = d.seconds(length)
    share = np.linspace(0, 1, n)
    x = np.stack([d.moving(rng.normal(size=n), low * (high / low) ** share, 1.8, "band") for _ in range(2)], 1)
    x = x * (share ** 2.2)[:, None]
    if tone:
        x += stack(d.note(tone) * 2 ** (share ** 1.5), n, rng, 5, 0.3) * (share ** 2.5)[:, None] * 0.35
    return d.ends(x, 0.02, 0.012)


def impact(rng, length=4.0, low=31):
    """The ground falls away."""
    n = d.seconds(length)
    t = d.times(n)
    hz = low + 55 * np.exp(-t / 0.12)
    x = np.sin(2 * np.pi * np.cumsum(hz) / d.SR) * d.fall(n, length * 0.75, 0.002)
    x = d.drive(x, 1.6)[:, None] * 0.9
    dust = np.stack([d.moving(rng.normal(size=n), 300 + 4200 * np.exp(-t / 0.18), 0.7) for _ in range(2)], 1) * d.fall(n, length * 0.45)[:, None]
    x = x + dust * 0.35
    return x + d.reverb(x, d.room(min(length, 3.5), rng, 0.01, 0.3))[:n] * 0.35


def pump(n, kicks, depth=0.6, back=0.16):
    """Loudness that ducks at every kick and comes back: the breathing of electronic music. kicks: seconds"""
    gain = np.ones(n)
    m = d.seconds(back * 3)
    dip = 1 - depth * np.clip(1 - np.linspace(0, 3, m), 0, 1) ** 1.5
    for at in kicks:
        i = d.seconds(at)
        if i < n:
            j = min(i + m, n)
            gain[i:j] = np.minimum(gain[i:j], dip[:j - i])
    # 3 ms to go down, so that it doesn't click
    return d._follow(gain, 1.0, 1 - np.exp(-1 / (0.003 * d.SR)))
