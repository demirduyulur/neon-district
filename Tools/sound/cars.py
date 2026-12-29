"""Cars: engines at four speeds each, tires on wet asphalt, gears, brakes, doors, horns, crashes and the siren.

An engine is a row of explosions. Each cylinder pushes a little harder or earlier than the next, and no two turns are the same:
that is what makes it rough. The pushes run through pipes and a muffler, the intake breathes noise in the same rhythm.
"""
import numpy as np
from numba import njit
from scipy.fft import irfft, rfft, rfftfreq

import dsp as d
from ambience import drops, modes

# The revs are also in NeonAudio.cpp, which fades between these loops.
ENGINES = {
    "Sport": {"halves": 0.7, "rpm": (950, 2600, 4600, 6800), "cylinders": 6, "pipes": (0.0044, 0.0050), "tail": 0.0118, "muffler": 2600, "open": 3.2, "intake": 0.62, "honk": (410, 9, 3), "ticks": 0.10, "knock": 0.0, "body": ((95, 5, 2.5), (180, 4, 3), (560, 4, 2))},
    "Taxi": {"halves": 0.88, "rpm": (750, 1700, 2900, 4300), "cylinders": 4, "pipes": (0.0061, 0.0064), "tail": 0.0175, "muffler": 900, "open": 1.4, "intake": 0.34, "honk": (260, 5, 2.5), "ticks": 0.16, "knock": 0.0, "body": ((70, 6, 3), (145, 5, 3), (330, 3, 2))},
    "Van": {"halves": 0.85, "rpm": (800, 1600, 2600, 3700), "cylinders": 4, "pipes": (0.0070, 0.0078), "tail": 0.0210, "muffler": 1200, "open": 1.9, "intake": 0.4, "honk": (190, 5, 2), "ticks": 0.12, "knock": 0.55, "body": ((62, 6, 3), (120, 5, 3), (420, 4, 2), (1500, 4, 2))},
}


@njit(cache=True)
def _pushes(out, at, level, rise, fall):
    """Places pressure pulses between the samples, so that the rhythm is exact."""
    n = len(out)
    length = int(fall * 9 * 48000)
    for k in range(len(at)):
        first = int(np.ceil(at[k]))
        for i in range(length):
            t = (first + i - at[k]) / 48000
            out[(first + i) % n] += level[k] * (np.exp(-t / fall) - np.exp(-t / rise))


def engine(name, index):
    car, rng = ENGINES[name], d.dice(name, index)
    rpm = car["rpm"][index]
    share = index / 3
    turns = max(round(2.6 * rpm / 120), 8)  # one turn of the crankshaft pair, all cylinders fire once
    n = round(turns * 120 / rpm * d.SR)
    n += n % 2
    cycle, cylinders = n / turns, car["cylinders"]
    degree = cycle / 720
    uneven, early = rng.normal(0, 0.09, cylinders), rng.normal(0, 1.1, cylinders)
    loose = 0.17 * (1 - share) ** 1.5 + 0.045
    f = rfftfreq(n, 1 / d.SR)
    s = 2j * np.pi * f
    total = np.zeros(len(f), complex)
    fires, strength = [], []
    for bank, pipe in enumerate(car["pipes"]):
        at, level = [], []
        for turn in range(turns):
            for c in range(bank, cylinders, 2):
                at.append((turn + c / cylinders) * cycle + (early[c] + rng.normal(0, 1.6 * loose * 8)) * degree)
                # Both halves of the engine never push equally hard. At high revs this keeps the tone deep.
                level.append(max((1 if bank else car["halves"]) + uneven[c] + rng.normal(0, loose), 0.1))
        fires += at
        strength += level
        push = np.zeros(n)
        fall = min(30 * degree / d.SR, 0.0045)
        _pushes(push, np.array(at) % n, np.array(level), fall * 0.16, fall)
        # The pipe throws a part of every push back, upside down.
        total += rfft(push - push.mean()) / (1 + 0.62 / (1 + s / (2 * np.pi * 2400)) * np.exp(-s * pipe))
    total /= 1 + 0.42 / (1 + s / (2 * np.pi * 900)) * np.exp(-s * car["tail"])
    x = irfft(total, n)
    # Loud pushes steepen in the pipe, that adds the bark.
    hard = car["open"] * (0.55 + 0.75 * share)
    x = d.drive(np.tile(x / np.abs(x).max(), 3), hard)[n:2 * n]
    muffle = car["muffler"] * (0.7 + 0.7 * share)
    x = irfft(rfft(x) / (1 + s / (2 * np.pi * muffle)) / (1 + s / (2 * np.pi * muffle * 3.2)) * s / (s + 2 * np.pi * 150), n)
    x = d.resonate(x, car["body"])
    x /= x.std()

    # Air rushes in, half a turn after every explosion.
    breath = np.zeros(n)
    window = np.hanning(int(210 * degree)) ** 1.3
    for at, level in zip(fires, strength):
        d.wrap(breath, window, at + 270 * degree, level)
    breath /= breath.max()
    air = d.noise(n, [(80, -22), (300, -5), (800, 0), (2200, -4), (6000, -13), (14000, -32)], rng) * (0.25 + breath)
    honk = irfft(rfft(breath - breath.mean()) * s / (s + 2 * np.pi * 220), n)
    hz, gain, q = car["honk"]
    air = d.resonate(air / air.std() * 0.55 + honk / honk.std() * 0.8, [(hz * (1 + 0.25 * share), gain, q)])
    x += air / air.std() * car["intake"] * (0.35 + 0.75 * share)

    # Valves and injectors tick, a diesel knocks.
    ticks = np.zeros(n)
    for turn in range(turns):
        for c in range(cylinders * 2):
            m = d.seconds(0.004)
            tick = d.bandpass(rng.normal(size=m), 3200, 9500) * d.fall(m, 0.0035)
            d.wrap(ticks, tick, (turn + (c + 0.37) / (cylinders * 2)) * cycle + rng.normal(0, 2) * degree, rng.uniform(0.5, 1.2))
    x += ticks / ticks.std() * car["ticks"] * (1 - 0.6 * share)
    if car["knock"]:
        knock = np.zeros(n)
        for at, level in zip(fires, strength):
            m = d.seconds(0.012)
            t = d.times(m)
            ring = sum(np.sin(2 * np.pi * hz * rng.uniform(0.97, 1.03) * t) * np.exp(-t / fade) for hz, fade in ((1350, 0.0021), (2250, 0.0015), (3400, 0.0009)))
            d.wrap(knock, ring, at + rng.normal(0, 1) * degree, level * np.exp(rng.normal(0, 0.45)))
        x += knock / knock.std() * car["knock"] * (1 - 0.35 * share)
    # Generator and gear wheels whine a little.
    order = rpm / 60
    t = d.times(n)
    for factor, level in ((13.5, 0.03), (22, 0.022), (37.5, 0.012)):
        cycles = round(factor * order * n / d.SR)
        x += np.sin(2 * np.pi * cycles * np.arange(n) / n) * level * (0.4 + share)
    x += d.noise(n, [(30, -4), (90, 0), (300, -8), (1500, -24), (6000, -44)], rng) * 0.10
    x = d.shape(x, [(24, -30), (38, -6), (60, 0), (3000, 0), (8000, -5 - 6 * (1 - car["open"] / 3.2)), (16000, -22)])
    return d.loud_loop(x, -18)


def squeal():
    """Tires that slide on a wet road: a wavering howl with a lot of hissing water."""
    n, rng = d.seconds(3.5), d.dice("squeal")
    x = np.zeros(n)
    for hz, level in ((742, 1), (811, 0.8), (1129, 0.35)):
        base = round(hz * 3.5) / 3.5
        bend = 1 + 0.022 * d.wander(n, 5, rng) + 0.008 * d.wander(n, 45, rng)
        bend /= bend.mean()
        x += d.osc(base * bend, kind="warm", phase=0) * level * np.clip(1 + 0.45 * d.wander(n, 7, rng), 0.05, 3)
    x = d.resonate(x, [(780, 5, 3), (1620, 7, 4), (2450, 5, 4)])
    x /= x.std()
    hiss = d.noise(n, [(150, -24), (700, -9), (2200, 0), (5000, -2), (9000, -8), (15000, -24)], rng) * np.clip(1 + 0.3 * d.wander(n, 12, rng), 0.2, 3)
    rumble = d.noise(n, [(40, -8), (90, 0), (250, -6), (900, -22), (4000, -50)], rng)
    return d.loud_loop(x * 0.62 + hiss * 0.62 + rumble * 0.25, -18)


def spray():
    """Tires roll through water: a wide hiss, drops against the wheel arches, a rumble below."""
    n, rng = d.seconds(6), d.dice("spray")
    x = d.noise(n, [(120, -24), (400, -9), (1000, -1), (2400, 0), (5000, -4), (9000, -11), (16000, -28)], rng) * (1 + 0.16 * d.wander(n, 3, rng))
    x += d.mono(drops(n, 420, (500, 2600), (4, 14), rng, 0.8, spread=0.9)) * 0.34
    x += d.mono(drops(n, 60, (180, 520), (12, 35), rng, 0.6, spread=0.7)) * 0.2
    x += d.noise(n, [(30, -12), (60, 0), (130, -2), (300, -12), (1200, -34)], rng) * 0.4
    return d.loud_loop(x, -18)


def thud(n, high, low, length, rng, dirt=0.3):
    """A dull hit whose pitch falls"""
    t = d.times(n)
    hz = low + (high - low) * np.exp(-t / (length * 0.18))
    return np.sin(2 * np.pi * np.cumsum(hz) / d.SR) * d.fall(n, length, 0.001) + d.lowpass(rng.normal(size=n), 700) * d.fall(n, length * 0.4) * dirt * 4


def click(n, low, high, length, rng):
    return d.bandpass(rng.normal(size=n), low, high) * d.fall(n, length, 0.0002)


def gear_change():
    rng = d.dice("gear")
    x = np.zeros(d.seconds(0.42))
    n = d.seconds(0.2)
    d.add(x, thud(n, 170, 85, 0.07, rng) * 0.6 + click(n, 700, 3200, 0.02, rng) * 1.4, d.seconds(0.004))
    d.add(x, thud(n, 210, 95, 0.09, rng) + click(n, 900, 4200, 0.026, rng) * 2 + modes(n, ((640, 0.3, 0.05), (1490, 0.25, 0.04), (2310, 0.15, 0.03)), rng), d.seconds(0.085))
    air = d.moving(rng.normal(size=d.seconds(0.26)), np.linspace(4200, 1800, d.seconds(0.26)), 1.2, "band") * d.fall(d.seconds(0.26), 0.3, 0.02)
    d.add(x, air * 0.4, d.seconds(0.13))
    return d.peak(d.ends(d.drive(x / np.abs(x).max(), 1.4), 0.001, 0.05), -3)


def brake():
    """A short squeak at the end of a stop."""
    rng, n = d.dice("brake"), d.seconds(1.3)
    t = d.times(n)
    bend = 1 + 0.012 * d.wander(n, 9, rng) - 0.05 * (t / 1.3) ** 2
    level = np.interp(t, (0, 0.12, 0.5, 0.95, 1.1, 1.3), (0, 0.5, 1, 0.55, 0.12, 0)) * (1 + 0.25 * d.wander(n, 14, rng))
    x = (np.sin(2 * np.pi * np.cumsum(1870 * bend) / d.SR) + 0.5 * np.sin(2 * np.pi * np.cumsum(2795 * bend) / d.SR) + 0.25 * np.sin(2 * np.pi * np.cumsum(4110 * bend) / d.SR)) * level * 0.3
    x += d.bandpass(rng.normal(size=n), 400, 3800, 1) * np.interp(t, (0, 0.1, 0.9, 1.15, 1.3), (0, 1, 0.7, 0.15, 0)) * 0.5
    d.add(x, thud(d.seconds(0.3), 90, 55, 0.16, rng) * 0.7, d.seconds(1.0))
    return d.peak(d.ends(x, 0.01, 0.05), -6)


def door(opens):
    rng = d.dice("door", opens)
    x = np.zeros(d.seconds(0.95))
    n = d.seconds(0.4)
    latch = modes(n, ((880, 0.5, 0.05), (1730, 0.45, 0.045), (2890, 0.35, 0.03), (4310, 0.2, 0.02)), rng, 0.02) + click(n, 1200, 6500, 0.012, rng) * 1.6
    if opens:
        d.add(x, latch, d.seconds(0.01), 0.9)
        d.add(x, latch[::1] * 0.7 + thud(n, 160, 110, 0.05, rng) * 0.6, d.seconds(0.075))
        # The rubber seal lets go, the hinge turns.
        m = d.seconds(0.5)
        suck = d.moving(rng.normal(size=m), np.linspace(500, 1500, m), 0.9, "band") * np.hanning(m) ** 1.4
        creak = d.osc(118 + 26 * d.wander(m, 6, rng), kind="thin")
        d.add(x, suck * 0.45 + d.bandpass(creak, 500, 2400) * np.hanning(m) * 0.05, d.seconds(0.12))
    else:
        slam = thud(n, 150, 68, 0.2, rng, 0.35) * 1.5 + d.resonate(click(n, 90, 900, 0.09, rng) * 2, [(190, 8, 4), (420, 5, 4)])
        d.add(x, slam, d.seconds(0.02))
        d.add(x, latch, d.seconds(0.026), 0.7)
        rattle = np.zeros(n)
        for k in range(7):
            d.add(rattle, click(d.seconds(0.03), 900, 5000, 0.012, rng), d.seconds(rng.uniform(0.02, 0.16)), rng.uniform(0.1, 0.4))
        d.add(x, rattle, d.seconds(0.05))
    x += d.mono(d.reverb(x, d.room(0.45, d.dice("doors"), 0.01, 0.4, early=0.2)))[:len(x)] * 0.2
    return d.peak(d.ends(x, 0.001, 0.15), -3)


def horn(tones, length, dark, name):
    """Two metal plates shake against each other: a buzz with hard edges, louder around 2 to 3 kHz."""
    rng, n = d.dice("horn", name), d.seconds(length)
    t = d.times(n)
    x = np.zeros(n)
    for hz in tones:
        bend = 1 - 0.035 * np.exp(-t / 0.018) + 0.0012 * d.wander(n, 25, rng)
        x += d.osc(hz * bend, kind="thin", phase=rng.random()) + 0.35 * d.osc(hz * bend, kind="saw", phase=rng.random())
    x = d.drive(x / np.abs(x).max(), 2.2)
    x = d.shape(np.concatenate((x, np.zeros(4800))), [(150, -20), (380, -3), (900, 0), (1900 * dark, 6), (3100 * dark, 5), (5500 * dark, -10), (12000, -34)])[:n]
    x *= d.adsr(n, 0.012, 0.1, 0.9, 0.03, length - 0.06)
    x = np.concatenate((x, np.zeros(d.seconds(0.8))))
    x += d.mono(d.reverb(x, d.room(0.8, d.dice("horn street"), 0.02, 0.4, early=0.35, size=0.09)))[:len(x)] * 0.16
    return d.peak(d.ends(x, 0.002, 0.3), -3)


def crash(size, number):
    """size: 0 a scratch, 1 a dent, 2 a wreck with broken windows"""
    rng = d.dice("crash", size, number)
    length = (0.9, 1.9, 3.4)[size]
    n = d.seconds(length)
    x = np.zeros(n)
    m = d.seconds(0.9)
    d.add(x, thud(min(m, n), (150, 125, 105)[size], (62, 48, 36)[size], (0.2, 0.4, 0.75)[size], rng, 0.5), 0, (1.0, 1.3, 1.5)[size])
    # The sheet metal folds: many small hits, dense at first
    many, spread = ((9, 0.05), (55, 0.13), (170, 0.3))[size]
    metal = np.zeros(n)
    for k in range(many):
        at = rng.exponential(spread)
        long = d.seconds(rng.uniform(0.05, 0.35 if size else 0.12))
        base = np.exp(rng.uniform(np.log(170), np.log(1500)))
        ring = modes(long, [(base * f, rng.uniform(0.3, 1), rng.uniform(0.03, 0.3 if size else 0.1)) for f in (1, 1.59, 2.31, 3.2, 4.6)], rng, 0.03) * 0.3
        ring += click(long, 350, 4500, rng.uniform(0.01, 0.05), rng) * 1.3
        d.add(metal, ring, d.seconds(at), np.exp(rng.normal(-0.4, 0.6)) * np.exp(-at / (spread * 3)))
    metal = d.drive(metal / np.abs(metal).max(), (1.5, 2.6, 3.6)[size])
    x = x / np.abs(x).max() * 0.9 + metal * (0.5, 0.7, 0.8)[size]
    crack = click(n, 1200, 7000, (0.02, 0.05, 0.09)[size], rng)
    x += crack / np.abs(crack).max() * (0.4, 0.5, 0.55)[size]
    if size:
        glass = np.zeros(n)
        burst = d.highpass(rng.normal(size=n), 3300) * d.fall(n, 0.16 * size, 0.002)
        d.add(glass, burst / np.abs(burst).max(), d.seconds(0.03), 0.55)
        for k in range((70, 260)[size - 1]):
            at = 0.03 + rng.exponential((0.22, 0.42)[size - 1])
            base = np.exp(rng.uniform(np.log(2600), np.log(8200)))
            shard = modes(d.seconds(0.14), [(base, 1, rng.uniform(0.02, 0.13)), (base * 1.47, 0.6, 0.05), (base * 2.09, 0.4, 0.03)], rng, 0.02)
            d.add(glass, shard, d.seconds(at), 0.16 * np.exp(rng.normal(0, 0.7)) * np.exp(-at * 0.9))
        x += glass * (0.45, 0.7)[size - 1]
    if size == 2:
        for k in range(9):
            # Loose parts land on the road.
            at = rng.uniform(0.7, 2.3)
            long = d.seconds(0.3)
            base = rng.uniform(300, 1400)
            d.add(x, modes(long, [(base, 1, 0.16), (base * 1.83, 0.7, 0.1), (base * 2.9, 0.5, 0.06)], rng, 0.02) + click(long, 500, 5000, 0.02, rng), d.seconds(at), 0.16 * np.exp(-at * 0.5))
    x = d.drive(x / np.abs(x).max(), 1.8)
    x += d.mono(d.reverb(x, d.room(1.4, d.dice("crash street"), 0.015, 0.45, early=0.25, size=0.08)))[:n] * 0.2
    return d.loud(d.ends(x, 0.0005, length * 0.35), (-20, -17, -14)[size], -1.6)


def pop(number):
    """Unburnt fuel explodes in the exhaust."""
    rng, n = d.dice("pop", number), d.seconds(0.45)
    x = thud(n, rng.uniform(190, 260), rng.uniform(75, 110), 0.12, rng, 0.8) + click(n, 300, 3800, rng.uniform(0.03, 0.06), rng) * 2.2
    x = d.resonate(x, [(rng.uniform(210, 290), 9, 5), (rng.uniform(600, 900), 6, 4)])
    x = d.drive(x / np.abs(x).max(), 2.5)
    x += d.mono(d.reverb(x, d.room(0.6, d.dice("pop street"), 0.02, 0.35, early=0.2)))[:n] * 0.2
    return d.peak(d.ends(x, 0.0005, 0.15), -3)


def siren():
    """Two tones that melt into each other, a fourth apart, from a loudspeaker on the roof. Both belong to D minor, like the music."""
    step = 0.66
    n = d.seconds(step * 4)
    t = d.times(n)
    high, low = d.note("A5"), d.note("E5")
    square = np.tanh(9 * np.sin(np.pi * t / step + 0.0001))
    hz = np.sqrt(high * low) * (high / low) ** (square / 2)
    hz *= round(hz.sum() / d.SR) / (hz.sum() / d.SR)
    x = d.osc(hz, kind="square") + 0.5 * d.osc(hz / 2 * round(hz.sum() / d.SR / 2) / (hz.sum() / d.SR / 2), kind="quarter")
    x = d.drive(x / np.abs(x).max(), 1.6)
    x = d.shape(x, [(250, -26), (550, -6), (900, 0), (1700, 2), (3000, -1), (4800, -12), (9000, -36)])
    x += d.mono(d.circle_reverb(x, d.room(1.6, d.dice("siren street"), 0.05, 0.4, early=0.4, size=0.12))) * 0.3
    return d.loud_loop(x, -17)


SOUNDS = {f"{name}{i + 1}": (lambda name=name, i=i: engine(name, i)) for name in ENGINES for i in range(4)}
SOUNDS |= {"TireSqueal": squeal, "TireSpray": spray, "GearChange": gear_change, "Brake": brake, "DoorOpen": lambda: door(True), "DoorClose": lambda: door(False),
           "Horn1": lambda: horn((d.note("F4"), d.note("A4")), 0.62, 1.0, 1), "Horn2": lambda: horn((d.note("E4") * 1.2, d.note("G4") * 1.2), 0.45, 0.95, 2), "Horn3": lambda: horn((d.note("D4"), d.note("F4")), 0.7, 0.8, 3),
           "Siren": siren, "Pop1": lambda: pop(1), "Pop2": lambda: pop(2), "Pop3": lambda: pop(3)}
SOUNDS |= {f"Crash{kind}{k}": (lambda size=size, k=k: crash(size, k)) for size, kind in enumerate(("Small", "Medium", "Heavy")) for k in (1, 2, 3)}
LOOPS = {f"{name}{i}" for name in ENGINES for i in (1, 2, 3, 4)} | {"TireSqueal", "TireSpray", "Siren"}
USES = ("ambience",)
