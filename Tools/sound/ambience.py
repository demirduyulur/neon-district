"""What surrounds the player: rain, thunder, the city, people and places. All loops are endless circles."""
import numpy as np
from numba import njit

import dsp as d


# ---- Rain ----

@njit(cache=True)
def _drops(out, at, hz, rise, decay, level, grit, left, right, late, seed):
    np.random.seed(seed)
    n = len(out)
    for k in range(len(at)):
        length = int(decay[k] * 7 * 48000) + 2
        fade = np.exp(-1.0 / (decay[k] * 48000))
        smooth = min(hz[k] * 2.0 / 48000, 0.9)
        phase, grain, envelope = np.random.random(), 0.0, level[k]
        for i in range(length):
            phase += hz[k] * (1 + rise[k] * i / length) / 48000
            tone = np.sin(2 * np.pi * phase)
            grain += smooth * (np.random.random() * 2 - 1 - grain)
            v = envelope * ((1 - grit[k]) + grit[k] * grain * 2.2) * tone
            if i < 16:
                v *= i / 16
            envelope *= fade
            out[(at[k] + i) % n, 0] += v * left[k]
            out[(at[k] + i + late[k]) % n, 1] += v * right[k]


def drops(n, rate, hz, decay, rng, grit=0.5, rise=0.0, spread=0.9, wide=0.9, middle=0.0, density=None):
    """A stereo layer of single drops. rate: per second. hz, decay (ms): lowest and highest. grit: 0 rings like a bubble, 1 is a pat.
    spread: how much louder some drops are. density: a curve over time that makes more or fewer of them."""
    count = int(rate * n / d.SR)
    at = rng.integers(0, n, count)
    if density is not None:
        at = at[rng.random(count) < density[at] / density.max()]
        count = len(at)
    between = lambda low, high: np.exp(rng.uniform(np.log(low), np.log(high), count))
    side = np.clip(rng.uniform(-wide, wide, count) + middle, -1, 1)
    angle = (side + 1) * np.pi / 4
    late = np.rint(np.clip(-side, 0, 1) * 26).astype(np.int64)
    out = np.zeros((n, 2))
    level = np.exp(rng.normal(0, spread, count))
    _drops(out, at, between(*hz), np.full(count, rise) * rng.random(count), between(*decay) / 1000 / 2.3, level, np.full(count, float(grit)), np.cos(angle), np.sin(angle), late, int(rng.integers(1 << 30)))
    return out / np.std(out)


def rain():
    """Rain on a street, from far to near: roofs and asphalt, puddles, a gutter on the left, single fat drops from the awnings."""
    n, rng = d.seconds(30), d.dice("rain")
    # Gusts: the drops come a little denser and thinner, differently on both sides.
    gust = np.clip(1 + 0.3 * d.wander(n, 0.22, rng) + 0.16 * d.wander(n, 1.1, rng), 0.35, 2)
    bed = d.noise(n, [(60, -26), (140, -13), (300, -6), (700, -3), (1500, -2), (3000, -6), (6000, -14), (10000, -24), (16000, -40)], rng, 2, 0.1)
    x = bed * 0.34 * (1 + 0.1 * d.wander(n, 0.3, rng, 2))
    x += drops(n, 1500, (1700, 6800), (1.4, 5), rng, 0.93, spread=1.15, density=gust) * 0.36
    x += drops(n, 300, (700, 3000), (4, 15), rng, 0.75, spread=1.1, density=gust) * 0.42
    x += drops(n, 34, (560, 2300), (18, 70), rng, 0.04, rise=0.55, spread=0.9) * 0.2
    x += drops(n, 60, (340, 1050), (25, 80), rng, 0.05, rise=0.35, spread=0.7, wide=0.25, middle=-0.55, density=1 + 0.35 * np.clip(d.wander(n, 0.4, rng), -2, 2)) * 0.16
    x += drops(n, 7, (380, 950), (18, 45), rng, 0.5, spread=0.5, wide=1) * 0.11
    x += drops(n, 9, (900, 2600), (12, 40), rng, 0.12, rise=0.4, spread=0.5, wide=1) * 0.13
    x += d.circle_reverb(x, d.room(1.1, d.dice("street"), 0.012, 0.4, early=0.05)) * 0.26
    return d.loud_loop(d.shape(x, [(50, -10), (110, 0), (5000, 0), (9000, -3), (16000, -12)]), -18)


def rain_roof():
    """Inside a parked car: every drop rings the sheet metal above."""
    n, rng = d.seconds(24), d.dice("roof")
    x = drops(n, 420, (330, 1500), (9, 32), rng, 0.45, spread=0.75) * 0.6
    x += drops(n, 46, (170, 460), (35, 95), rng, 0.15, spread=0.6) * 0.42
    x += drops(n, 700, (1800, 4600), (1.5, 4), rng, 0.9, spread=0.7) * 0.2
    x = d.resonate(x, [(142, 6, 5), (229, 8, 7), (351, 7, 8), (518, 6, 9), (764, 4, 8), (1190, 3, 7)])
    x = x / x.std() + d.noise(n, [(40, -14), (120, -4), (260, 0), (600, -7), (1500, -20), (5000, -44)], rng, 2, 0.4) * 0.5
    x += d.circle_reverb(x, d.room(0.14, d.dice("cabin"), 0.001, 0.2)) * 0.5
    x = d.shape(x, [(30, -12), (80, 0), (900, 0), (3000, -7), (8000, -20)])
    return d.loud_loop(x * (1 + 0.08 * d.wander(n, 0.15, rng, 2)), -18)


def rain_umbrella():
    """Drops on stretched cloth, close to the ears."""
    n, rng = d.seconds(20), d.dice("umbrella")
    x = drops(n, 190, (420, 1700), (6, 17), rng, 0.72, spread=0.85, wide=0.75) * 0.75
    x += drops(n, 24, (240, 620), (18, 40), rng, 0.35, spread=0.5, wide=0.6) * 0.4
    x += drops(n, 380, (1900, 5200), (1.5, 5), rng, 0.95, spread=0.8) * 0.22
    x = d.resonate(x, [(310, 5, 2.5), (640, 4, 2.5), (1450, 3, 2)])
    x = x / x.std()
    x += drops(n, 5, (700, 1900), (20, 50), rng, 0.03, rise=0.6, spread=0.4, wide=1) * 0.1
    x += d.noise(n, [(100, -30), (400, -10), (1200, -2), (3500, -4), (8000, -16), (15000, -34)], rng, 2, 0.1) * 0.3
    x += d.circle_reverb(x, d.room(0.09, d.dice("cloth"), 0.001, 0.4)) * 0.3
    return d.loud_loop(x, -18)


def modes(n, partials, rng, spread=0.0):
    """Something solid that was hit. partials: [(Hz, loudness, seconds until 60 dB less), ...]"""
    t = d.times(n)
    x = np.zeros(n)
    for hz, level, length in partials:
        x += level * np.sin(2 * np.pi * hz * (1 + rng.normal(0, spread)) * t + rng.uniform(0, 1.5)) * np.exp(-6.91 * t / length)
    return x


def drip(rng, kind="puddle", size=1.0):
    """One drop from a gutter. kind: puddle, tin or stone"""
    n = d.seconds(0.4)
    t = d.times(n)
    if kind == "puddle":
        # The drop hits, then the air bubble that it dragged down sings and rises.
        hz = rng.uniform(650, 1500) / size
        start = d.seconds(rng.uniform(0.008, 0.02))
        bubble = np.sin(2 * np.pi * hz * (t + 2.4 * t ** 2)) * d.fall(n, rng.uniform(0.07, 0.16), 0.002)
        x = d.bandpass(rng.normal(size=n), 1500, 7000) * d.fall(n, 0.012) * 0.25
        d.add(x, bubble, start)
        d.add(x, bubble[:n // 2] * 0.3, start + d.seconds(rng.uniform(0.04, 0.09)))
    elif kind == "tin":
        base = rng.uniform(520, 1100) / size
        x = modes(n, [(base, 1, 0.14), (base * 1.72, 0.6, 0.1), (base * 2.61, 0.5, 0.07), (base * 4.3, 0.3, 0.04)], rng, 0.02)
        x += d.bandpass(rng.normal(size=n), 900, 5000) * d.fall(n, 0.008) * 0.5
    else:
        x = d.bandpass(rng.normal(size=n), 500, 3500) * d.fall(n, 0.02) * 0.8 + np.sin(2 * np.pi * 240 * t) * d.fall(n, 0.03) * 0.4
    return x * rng.uniform(0.6, 1)


def drips():
    """An alley: six leaking gutters, each with its own rhythm, and a downpipe."""
    n, rng = d.seconds(24), d.dice("drips")
    dry = np.zeros(n)
    for kind, every, level, size in (("puddle", 1.31, 1, 1), ("puddle", 2.17, 0.7, 1.4), ("tin", 1.73, 0.5, 1), ("tin", 3.1, 0.4, 0.7), ("stone", 0.83, 0.35, 1), ("puddle", 0.57, 0.28, 0.7)):
        count = round(24 / every)
        for k in range(count):
            d.wrap(dry, drip(rng, kind, size) * level, (k + rng.normal(0, 0.035)) * n / count)
    x = dry / np.abs(dry).max()
    trickle = d.mono(drops(n, 70, (420, 1500), (15, 60), rng, 0.06, rise=0.4, spread=0.6)) * 0.02
    trickle += d.noise(n, [(100, -40), (500, -12), (1500, 0), (4000, -8), (9000, -26)], rng) * 0.008
    x = x + trickle * (1 + 0.25 * d.wander(n, 0.3, rng))
    x += d.mono(d.circle_reverb(x, d.room(1.3, d.dice("alley"), 0.008, 0.5, early=0.3, size=0.05))) * 0.5
    return d.loud_loop(x, -24)


@njit(cache=True)
def _claps(out, at, level, width, side):
    """Every piece of a lightning bolt sends out a short push and pull of air."""
    n = len(out)
    for k in range(len(at)):
        w = int(width[k])
        for i in range(w):
            j = at[k] + i
            if j < n:
                v = level[k] * (1 - 2 * i / w)
                out[j, 0] += v * (1 - side[k])
                out[j, 1] += v * (1 + side[k])


def signal_smooth(x, width):
    """Runs a soft window over a list."""
    window = np.hanning(width * 2 + 1)
    return np.convolve(np.pad(x, width, mode="wrap"), window / window.sum(), "valid")


def thunder(number, distance, length, dull):
    """A crooked bolt of several kilometers. The sound of its far parts arrives later, that makes it roll."""
    rng = d.dice("thunder", number)
    pieces, power = [], []
    for branch in range(7):
        count = 900 if branch == 0 else 520
        push = np.array([0, 0, 1.0]) if branch == 0 else np.array([rng.normal(), rng.normal(), 0.12])
        turn = np.cumsum(rng.normal(0, 0.24, (count, 3)), 0)
        turn -= np.linspace(0, 1, count)[:, None] * turn[-1]
        step = push / np.linalg.norm(push) + turn * 0.33
        start = np.zeros(3) if branch == 0 else pieces[0][rng.integers(300, len(pieces[0]))]
        pieces.append(start + np.cumsum(step * rng.uniform(4, 9, (count, 1)), 0))
        # The current isn't the same everywhere: some hundred meters are much louder than others.
        slow = signal_smooth(rng.normal(size=count), 45)
        power.append(np.exp(1.15 * slow / slow.std() + 0.45 * rng.normal(size=count)) * (1 if branch == 0 else 0.6))
    at = np.vstack(pieces)
    toward = at - np.array([distance, 0, 0])
    far = np.linalg.norm(toward, axis=1)
    late = (far - far.min()) / 340
    n = d.seconds(length)
    level = np.concatenate(power) / far ** 1.3
    x = np.zeros((n, 2))
    side = np.clip(toward[:, 1] / far * 1.6, -0.8, 0.8)
    _claps(x, (late * d.SR).astype(np.int64) + 400, level, rng.uniform(0.006, 0.03, len(at)) * d.SR, side)
    x = d.lowpass(x, dull, 1)
    x = d.lowpass(x, dull * 3, 2)
    x = x / np.abs(x).max()
    wet = d.reverb(x, d.room(5.0, d.dice("sky", number), 0.05, 0.05, low=1.3))[:n]
    x = x + wet / np.abs(wet).max() * 0.8
    x = d.highpass(x, 24)
    x = d.ends(x, 0.004, length * 0.45)
    return d.loud(x, -17, -2)


# ---- The city ----

def city():
    """Far traffic, ventilation and a train somewhere, all of it soft and low."""
    n, rng = d.seconds(32), d.dice("city")
    x = d.noise(n, [(22, -14), (45, 0), (90, -2), (180, -8), (400, -17), (1000, -30), (3000, -52)], rng, 2, 0.4) * 0.8
    wash = d.noise(n, [(80, -24), (250, -8), (700, 0), (1500, -5), (3500, -15), (8000, -34)], rng, 2, 0.1)
    x += wash * 0.2 * (1 + 0.28 * d.wander(n, 0.15, rng, 2))
    for k in range(17):
        # A car drives by a few streets away.
        long = d.seconds(rng.uniform(5, 9))
        t = np.linspace(-1, 1, long)
        near = 1 / (1 + (t / rng.uniform(0.16, 0.34)) ** 2) * (1 - t ** 2)
        tires = d.moving(d.noise(long, [(60, -10), (200, 0), (900, -2), (2500, -9), (7000, -26)], rng), 300 + 2300 * near)
        turn = rng.uniform(46, 88) * (1 - 0.05 * np.tanh(t * 6))
        engine = d.lowpass(d.osc(turn * 2, kind="warm") + 0.6 * d.osc(turn, kind="warm"), 340)
        way = rng.choice((-1, 1))
        d.wrap(x, d.pan((tires * 0.32 + engine * 0.2) * near, way * t * 0.8) * rng.uniform(0.25, 0.75), rng.integers(n))
    t = d.times(n)
    for hz, level in ((50, 0.05), (100, 0.06), (87, 0.05), (174.125, 0.025), (300, 0.012), (231.5, 0.014)):
        x += d.pan(np.sin(2 * np.pi * hz * t + rng.uniform(0, 6)) * (1 + 0.3 * d.wander(n, 0.1, rng)), rng.uniform(-0.7, 0.7)) * level
    # Wheels over rail joints, far behind the buildings
    rails = np.zeros(n)
    knock = d.bandpass(rng.normal(size=d.seconds(0.09)), 160, 900) * d.fall(d.seconds(0.09), 0.08)
    for k in range(15):
        for pause in (0, 0.13, 0.36, 0.49):
            d.wrap(rails, knock * np.sin(np.pi * (k + 0.5) / 15), d.seconds(9 + k * 0.86 + pause))
    x += d.circle_reverb(rails, d.room(3, d.dice("rails"), 0.05, 0.1)) * 0.22
    for hz, at, side in ((392, 5.4, -0.6), (440, 5.4, -0.6), (349, 22.3, 0.7)):
        horn = d.ends(d.lowpass(d.osc(hz, d.seconds(0.5), "thin"), 900), 0.03, 0.12)
        d.wrap(x, d.pan(horn, side) * 0.012, d.seconds(at))
    x += d.circle_reverb(x, d.room(4, d.dice("skyline"), 0.06, 0.1)) * 0.35
    return d.loud_loop(x, -18)


VOWELS = np.array([(790, 1250, 2550), (310, 2230, 3000), (350, 1300, 2300), (490, 1920, 2560), (500, 870, 2500)], "f8")


def phrase(rng, base, throat, syllables, speed):
    """Somebody says something without words: vowels that melt into each other, a few consonants, a melody."""
    long = d.seconds(syllables / speed + 0.12)
    t = d.times(long)
    knots = np.arange(syllables + 1) / speed
    vowels = VOWELS[rng.integers(0, 5, syllables + 1)] * throat * rng.normal(1, 0.03, (syllables + 1, 3))
    beat = t * speed % 1
    accents = rng.choice((0.4, 0.7, 1.0), syllables + 1)
    level = np.sin(np.pi * np.clip(beat * 1.08, 0, 1)) ** 0.55 * accents[np.minimum((t * speed).astype(int), syllables)]
    level[t > syllables / speed] = 0
    level = d.lowpass(level, 28, 1)
    melody = base * 2 ** (np.interp(t, knots, rng.normal(0, 2.2, syllables + 1) + np.linspace(2.4, -2.6, syllables + 1)) / 12)
    voice = d.osc(melody * (1 + 0.006 * d.wander(long, 22, rng)), kind="saw") + rng.normal(0, 0.12, long)
    out = np.zeros(long)
    for k, gain, width in ((0, 1.0, 7), (1, 0.85, 10), (2, 0.5, 13)):
        out += d.moving(voice, np.interp(t, knots, vowels[:, k]), width, "band") * gain
    out *= level
    for k in range(syllables):
        if rng.random() < 0.45:
            # s, k, t and sh
            m = d.seconds(rng.uniform(0.02, 0.09))
            hiss = d.bandpass(rng.normal(size=m), rng.uniform(1800, 3800), rng.uniform(4500, 8000)) * np.hanning(m)
            d.add(out, hiss, d.seconds(knots[k]) - m // 2, 0.09 * accents[k])
    return out


def crowd():
    """Sixty people talk while they cross the street. No word can be understood."""
    n, rng = d.seconds(30), d.dice("crowd")
    dry = np.zeros((n, 2))
    for person in range(60):
        female = rng.random() < 0.5
        base, throat = (rng.uniform(175, 245), 1.16) if female else (rng.uniform(92, 142), 1.0)
        far = rng.uniform(1, 5.5)
        side, speed = rng.uniform(-1, 1), rng.uniform(4.2, 7)
        at = rng.uniform(0, 30)
        end = at + 30 - 1.5
        while at < end:
            syllables = int(rng.integers(3, 15))
            if at + syllables / speed > end:
                break
            line = d.lowpass(phrase(rng, base, throat, syllables, speed), 7500 / far ** 0.7, 1)
            d.wrap(dry, d.pan(line, side + 0.1 * np.sin(at)), d.seconds(at), 1 / far ** 0.8)
            at += syllables / speed + rng.exponential(1.6) + 0.25
    dry /= dry.std()
    steps = drops(n, 26, (180, 700), (25, 60), rng, 0.85, spread=0.5) * 0.12
    x = dry + steps + d.noise(n, [(80, -20), (250, -4), (500, 0), (1100, -6), (2500, -16), (7000, -36)], rng, 2, 0.1) * 0.2
    x += d.circle_reverb(x, d.room(1.5, d.dice("square"), 0.02, 0.4, early=0.1, size=0.06)) * 0.55
    return d.loud_loop(d.shape(x, [(60, -16), (140, -2), (500, 0), (1500, 2), (3500, 4), (6000, 2), (12000, -6)]), -18)


# ---- Places ----

def peeyo(low, high, length, rng):
    """A chirp that slides from high to low, like the ones at crossings."""
    n = d.seconds(length + 0.05)
    t = d.times(n)
    slide = low + (high - low) * np.exp(-t / 0.028)
    x = np.sin(2 * np.pi * np.cumsum(slide) / d.SR) + 0.22 * np.sin(4 * np.pi * np.cumsum(slide) / d.SR) + 0.1 * np.sin(6 * np.pi * np.cumsum(slide) / d.SR)
    return x * d.adsr(n, 0.004, 0.12, 0.5, 0.05, length)


def crossing():
    """The green signal: a melody of two-tone chirps, question and answer. 8 seconds."""
    rng = d.dice("crossing")
    beat = 0.5
    n = d.seconds(16 * beat)
    x = np.zeros(n)
    tune = [(0, "C6"), (1, "C6"), (2, "A5"), (3, "F5"), (4, "G5"), (5, "G5"), (6, "C6"), (8, "D6"), (9, "D6"), (10, "C6"), (11, "A5"), (12, "G5"), (13, "A5"), (14, "F5")]
    for at, name in tune:
        hz = d.note(name)
        d.wrap(x, peeyo(hz, hz * 1.335, 0.13, rng), d.seconds(at * beat))
        d.wrap(x, peeyo(hz * 0.749, hz, 0.12, rng) * 0.8, d.seconds((at + 0.42) * beat))
    # A small loudspeaker on a pole
    x = d.shape(x, [(200, -40), (600, -9), (1000, 0), (2600, 3), (4500, -4), (8000, -24)])
    x += d.mono(d.circle_reverb(x, d.room(0.9, d.dice("pole"), 0.03, 0.5, early=0.3, size=0.08))) * 0.25
    return d.loud_loop(x, -20)


def bellnote(hz, length, bright=1.0):
    """A soft synthetic bell"""
    n = d.seconds(length)
    t = d.times(n)
    x = np.sin(2 * np.pi * hz * t + 1.6 * bright * np.exp(-t * 9 / length) * np.sin(2 * np.pi * hz * 3.5 * t))
    x += 0.5 * np.sin(2 * np.pi * hz * 2 * t + 0.8 * bright * np.exp(-t * 14 / length) * np.sin(2 * np.pi * hz * 7 * t))
    return x * d.fall(n, length, 0.002)


def jingle():
    """A shop greets its guests: our own tune, 6/8, in F."""
    x = np.zeros(d.seconds(5.2))
    step = 0.17
    for at, name, long in ((0, "F5", 1.2), (1, "A5", 1.2), (2, "C6", 1.4), (3, "A5", 1), (5, "D6", 1.6), (6, "C6", 1.4), (8, "A#5", 1.2), (9, "G5", 1.2), (10, "A5", 1.4), (11, "C6", 1.2), (12, "F6", 2.4)):
        d.add(x, bellnote(d.note(name), long), d.seconds(at * step), 0.6)
    for at, names in ((0, ("F3", "C4")), (3, ("F3", "A3")), (6, ("A#3", "D4")), (9, ("C4", "E4")), (12, ("F3", "A3", "C4"))):
        for name in names:
            long = d.seconds(1.6 if at == 12 else 0.55)
            d.add(x, d.lowpass(d.osc(d.note(name), long, "triangle"), 1400) * d.adsr(long, 0.01, 0.3, 0.4, 0.15), d.seconds(at * step), 0.22)
    x = d.bandpass(x, 220, 6500, 1)
    x += d.mono(d.reverb(x, d.room(0.7, d.dice("shop"), 0.01, 0.5))[:len(x)]) * 0.3
    return d.loud(d.ends(x, 0.001, 0.5), -19)


def arcade():
    """Six machines play at once, balls rattle through steel pins, somebody wins. 24 seconds: every tempo fits exactly."""
    n, rng = d.seconds(24), d.dice("arcade")
    x = np.zeros(n)
    chords = {"Dm": (62, 65, 69), "Bb": (58, 62, 65), "F": (53, 57, 60), "C": (60, 64, 67), "Gm": (55, 58, 62), "Am": (57, 60, 64)}
    machines = ((120, "thin", ("Dm", "Bb", "F", "C"), 12, 0.8, 2), (140, "quarter", ("F", "C", "Dm", "Bb"), 12, 0.6, 4), (160, "square", ("Gm", "Bb", "F", "C"), 0, 0.5, 2), (100, "triangle", ("Bb", "F", "Gm", "Am"), 12, 0.7, 4))
    for bpm, kind, progress, up, level, split in machines:
        own = np.zeros(n)
        steps = round(24 * bpm / 60 * split)
        pattern = rng.integers(0, 4, 16)
        rests = rng.random(16) < 0.22
        long = d.seconds(60 / bpm / split * 0.9)
        for k in range(steps):
            chord = chords[progress[(k // (split * 4)) % 4]]
            if rests[k % 16]:
                continue
            key = chord[pattern[k % 16] % 3] + up + (12 if pattern[k % 16] == 3 else 0)
            d.wrap(own, d.osc(d.note(key), long, kind) * d.adsr(long, 0.002, 0.08, 0.35, 0.02), k * n / steps)
            if k % split == 0:
                d.wrap(own, d.osc(d.note(chord[0] - 12), long * 2, "square") * d.adsr(long * 2, 0.002, 0.2, 0.3, 0.03), k * n / steps, 0.6)
            if k % (split * 2) == split:
                m = d.seconds(0.09)
                d.wrap(own, d.highpass(rng.normal(size=m), 1500) * d.fall(m, 0.09), k * n / steps, 0.5)
        x += d.shape(own / own.std(), [(80, -14), (300, 0), (3000 * level, 0), (9000, -22)]) * level
    # Steel balls between pins
    balls = d.mono(drops(n, 75, (3800, 9000), (12, 45), rng, 0.12, spread=0.7, density=1 + 0.8 * np.clip(d.wander(n, 0.35, rng), -1, 2)))
    x += balls * 0.42
    for k in range(9):
        at, base = rng.uniform(0, 24), d.note(rng.choice(("D6", "F6", "A6", "C6")))
        for i in range(int(rng.integers(5, 12))):
            d.wrap(x, bellnote(base * (1, 1.2, 1.5, 2)[i % 4], 0.25, 0.6), d.seconds(at + i * 0.075), 0.7)
    voices = d.mono(np.zeros((n, 2)))
    for k in range(18):
        d.wrap(voices, phrase(rng, rng.uniform(120, 260), rng.uniform(1, 1.2), int(rng.integers(3, 9)), 5.5), rng.integers(n))
    x += voices / voices.std() * 0.3
    x += d.noise(n, [(60, -14), (150, 0), (500, -3), (2000, -12), (7000, -30)], rng) * 0.35
    x += d.mono(d.circle_reverb(x, d.room(1.0, d.dice("hall"), 0.01, 0.5))) * 0.5
    return d.loud_loop(d.shape(x, [(50, -18), (140, 0), (4000, 0), (12000, -12)]), -18)


def neon_buzz():
    """The transformer of a neon sign: 100 Hz with sharp edges, and a tube that crackles now and then."""
    n, rng = d.seconds(4), d.dice("neon")
    t = d.times(n)
    x = np.zeros(n)
    for k in range(1, 46):
        x += np.sin(2 * np.pi * 100 * k * t + rng.uniform(0, 6)) / k ** 0.85 * (1.0 if k % 2 else 0.7) * (1 + 0.15 * d.wander(n, 3, rng))
    x += np.sin(2 * np.pi * 50 * t) * 0.6
    gas = d.noise(n, [(200, -40), (1500, -12), (4000, 0), (8000, -3), (14000, -16)], rng) * (0.4 + 0.6 * np.abs(np.sin(2 * np.pi * 50 * t)) ** 6)
    x = x / x.std() + gas * 0.35
    crackle = np.zeros(n)
    for k in range(26):
        m = d.seconds(0.012)
        d.wrap(crackle, d.highpass(rng.normal(size=m), 1800) * d.fall(m, rng.uniform(0.002, 0.01)), rng.choice((0.9, 2.6, 3.4)) * d.SR + rng.normal(0, 0.05) * d.SR, rng.uniform(0.3, 1.4))
    flicker = 1 - 0.55 * np.clip(d.wander(n, 9, rng) - 1.2, 0, 1)
    x = d.shape(x * flicker + crackle, [(40, -10), (100, -4), (400, 0), (2500, 2), (7000, -4), (15000, -16)])
    return d.loud_loop(x, -23)


def hum():
    """A substation: deep, even, with a slow beat."""
    n, rng = d.seconds(4), d.dice("hum")
    t = d.times(n)
    x = sum(level * np.sin(2 * np.pi * hz * t + rng.uniform(0, 6)) for hz, level in ((50, 0.6), (100, 1.0), (100.5, 0.35), (150, 0.2), (200, 0.5), (200.75, 0.2), (300, 0.3), (400, 0.16), (500, 0.1), (600, 0.08), (800, 0.04)))
    x = x / x.std() + d.noise(n, [(40, -8), (100, 0), (300, -10), (1500, -26), (5000, -46)], rng) * 0.16
    return d.loud_loop(x, -20)


def helicopter():
    """Four blades far above the roofs. The wind carries the sound closer and away again."""
    n, rng = d.seconds(10), d.dice("helicopter")
    rate = 19.2  # blades per second, 192 in the loop
    x = np.zeros(n)
    for k in range(192):
        m = d.seconds(0.085)
        t = d.times(m)
        push = np.sin(2 * np.pi * (74 * t - 170 * t ** 2)) * d.fall(m, 0.075, 0.004) + d.bandpass(rng.normal(size=m), 90, 700) * d.fall(m, 0.05, 0.004) * 0.35
        d.wrap(x, push * (1 + 0.14 * (k % 4 == 0) + rng.normal(0, 0.06)), k * n / 192 + rng.normal(0, 25))
    t = d.times(n)
    x = x / x.std() + d.noise(n, [(40, -6), (120, 0), (400, -8), (1500, -24), (5000, -50)], rng) * 0.35 * (1 + 0.4 * np.sin(2 * np.pi * rate * t))
    x += (np.sin(2 * np.pi * 96 * t) + 0.6 * np.sin(2 * np.pi * 192 * t) + 0.3 * np.sin(2 * np.pi * 288 * t)) * 0.16
    x += np.sin(2 * np.pi * 2350 * t + 3 * d.wander(n, 0.6, rng)) * 0.012
    x = d.shape(x * (1 + 0.22 * d.wander(n, 0.35, rng)), [(35, -8), (60, 0), (500, -2), (1500, -14), (6000, -36)])
    x += d.mono(d.circle_reverb(x, d.room(2.5, d.dice("roofs"), 0.09, 0.1))) * 0.4
    return d.loud_loop(x, -19)


SOUNDS = {"Rain": rain, "RainRoof": rain_roof, "RainUmbrella": rain_umbrella, "Drips": drips, "City": city, "Crowd": crowd, "Crossing": crossing, "Jingle": jingle, "Arcade": arcade,
          "NeonBuzz": neon_buzz, "Hum": hum, "Helicopter": helicopter,
          "Thunder1": lambda: thunder(1, 3500, 12, 260), "Thunder2": lambda: thunder(2, 6000, 14, 150), "Thunder3": lambda: thunder(3, 9500, 15, 95)}
LOOPS = {"Rain", "RainRoof", "RainUmbrella", "Drips", "City", "Crowd", "Crossing", "Arcade", "NeonBuzz", "Hum", "Helicopter"}
