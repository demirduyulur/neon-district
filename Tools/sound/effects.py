"""Everything short: steps, the blackout, broken screens, tools, and the sounds of the interface and the missions."""
import numpy as np

import dsp as d
import synth
from ambience import bellnote, modes
from cars import click, thud


# ---- On foot ----

def step(number, run=False):
    """A sole on wet asphalt: heel, toe, a thin splash and a few drops."""
    rng = d.dice("step", number, run)
    n = d.seconds(0.42)
    x = np.zeros(n)
    m = d.seconds(0.2)
    gap = rng.uniform(0.03, 0.045) if run else rng.uniform(0.07, 0.105)
    for at, level in ((0.003, 1.0), (0.003 + gap, 0.72 if run else 0.55)):
        d.add(x, thud(m, rng.uniform(150, 200), rng.uniform(72, 95), rng.uniform(0.035, 0.055), rng, 0.25), d.seconds(at), level * (0.75 if run else 0.55))
        d.add(x, click(m, rng.uniform(500, 800), rng.uniform(2200, 3400), rng.uniform(0.02, 0.035), rng), d.seconds(at), level * 0.9)
        wet = d.bandpass(rng.normal(size=m), rng.uniform(1600, 2400), rng.uniform(6500, 9500), 1) * d.fall(m, rng.uniform(0.07, 0.13) * (1.3 if run else 1), rng.uniform(0.003, 0.008))
        d.add(x, wet, d.seconds(at + 0.004), level * (0.5 if run else 0.33))
    for k in range(int(rng.integers(3, 8)) + 4 * run):
        long = d.seconds(0.03)
        t = d.times(long)
        hz = rng.uniform(1300, 4200)
        d.add(x, np.sin(2 * np.pi * hz * (t + 5 * t ** 2)) * d.fall(long, rng.uniform(0.012, 0.03)), d.seconds(rng.uniform(0.03, 0.28)), rng.uniform(0.02, 0.09))
    return d.peak(d.ends(d.drive(x / np.abs(x).max(), 1.3), 0.001, 0.08), -3)


def step_metal(number):
    """A steel stair: the same shoe, but the whole grating answers."""
    rng = d.dice("metal step", number)
    n = d.seconds(0.75)
    x = np.zeros(n)
    base = rng.uniform(205, 250)
    ring = modes(n, [(base, 0.9, 0.35), (base * 1.93, 0.7, 0.3), (base * 3.17, 0.5, 0.24), (base * 4.9, 0.35, 0.16), (base * 7.4, 0.2, 0.1), (base * 11.2, 0.12, 0.06)], rng, 0.015)
    for at, level in ((0.002, 1), (0.002 + rng.uniform(0.07, 0.1), 0.5)):
        d.add(x, ring * 0.55 + thud(n, 170, 85, 0.05, rng) * 0.8 + click(n, 800, 5000, 0.015, rng) * 0.9, d.seconds(at), level)
    return d.peak(d.ends(x, 0.001, 0.2), -3)


# ---- Power and screens ----

def breaker(rng, size=1.0):
    """A big switch somewhere in the district"""
    n = d.seconds(0.7)
    x = thud(n, 150 / size, 46 / size, 0.35, rng, 0.5) + click(n, 700, 4200, 0.03, rng) * 1.2
    return x + modes(n, ((320 / size, 0.35, 0.22), (611 / size, 0.25, 0.16), (1260 / size, 0.16, 0.09)), rng, 0.02)


def power(on):
    """Block after block goes dark, or comes back. Stereo, because it happens all around."""
    rng = d.dice("power", on)
    n = d.seconds(6.5)
    t = d.times(n)
    dry, x = np.zeros((n, 2)), np.zeros((n, 2))
    if not on:
        # Every transformer runs down like a tape that stops.
        fall = np.exp(-np.clip(t - 0.12, 0, None) / 0.85)
        for hz, side, level in ((100, 0, 1), (149, -0.6, 0.5), (202, 0.6, 0.6), (305, -0.3, 0.35), (407, 0.4, 0.25), (1210, 0.7, 0.05), (1580, -0.7, 0.04)):
            x += d.pan(d.osc(np.maximum(hz * (0.12 + 0.88 * fall), 12), kind="saw") * fall ** 0.8, side) * level * 0.4
        x = d.moving(x, 200 + 4500 * fall, 0.8)
        times_, levels = (0.10, 0.34, 0.52, 0.95, 1.5, 2.3), (1, 0.55, 0.7, 0.45, 0.32, 0.2)
        spark = d.highpass(rng.normal(size=n), 2500) * np.where(rng.random(n) < 0.02, 1, 0) * np.exp(-((t - 0.2) / 0.1) ** 2)
        x += d.pan(spark, 0.3) * 0.8
        sub = np.sin(2 * np.pi * np.cumsum(28 + 40 * np.exp(-t / 0.5)) / d.SR) * d.fall(n, 4.2, 0.01) * np.interp(t, (0, 0.1, 0.16), (0, 0, 1))
        x += sub[:, None] * 0.8
    else:
        climb = np.clip((t - 0.25) / 2.2, 0, 1) ** 1.6
        for hz, side, level in ((100, 0, 1), (150, -0.6, 0.4), (200, 0.6, 0.55), (300, -0.3, 0.3), (400, 0.4, 0.22)):
            x += d.pan(d.osc(np.maximum(hz * (0.15 + 0.85 * climb), 12), kind="saw") * climb, side) * level * 0.3
        x = d.moving(x, 150 + 3800 * climb, 0.8) * np.interp(t, (0, 0.3, 2.6, 6.5), (0, 1, 1, 0))[:, None]
        times_, levels = (0.08, 0.7, 1.1, 1.45, 1.75, 2.05, 2.3), (0.8, 0.35, 0.45, 0.5, 0.6, 0.7, 1)
        for k in range(16):
            # Neon tubes stutter before they stay on.
            m = d.seconds(rng.uniform(0.03, 0.12))
            tube = d.bandpass(d.osc(100, m, "thin", rng.random()), 900, 7000, 1) * np.hanning(m) ** 0.3
            d.add(dry, d.pan(tube, rng.uniform(-0.9, 0.9)), d.seconds(rng.uniform(0.8, 2.8)), rng.uniform(0.1, 0.35))
        glow = synth.stack(d.note("D4"), n, rng, 5, 0.12, "saw") + synth.stack(d.note("A4"), n, rng, 5, 0.12, "saw") * 0.8 + synth.stack(d.note("E5"), n, rng, 5, 0.12, "saw") * 0.5
        x += d.moving(glow, 900 + 1600 * climb, 0.7) * np.interp(t, (0, 1.6, 2.9, 6.3), (0, 0, 1, 0))[:, None] * 0.18
    for at, level in zip(times_, levels):
        d.add(dry, d.pan(breaker(rng, rng.uniform(0.85, 1.3)), rng.uniform(-0.8, 0.8) if level < 0.8 else 0), d.seconds(at), level)
    x += dry * 0.8
    x += d.reverb(dry + x * 0.3, d.room(3.6, d.dice("blackout"), 0.03, 0.35, early=0.2, size=0.12))[:n] * 0.42
    return d.loud(d.ends(x, 0.004, 2.0), -16, -2)


def glitch(number):
    """A screen loses its picture: torn tones, frozen blocks, silence, again."""
    rng = d.dice("glitch", number)
    n = d.seconds((0.38, 0.55, 0.8)[number - 1])
    x = np.zeros(n)
    at = 0
    while at < n - 400:
        m = int(rng.choice((480, 960, 1440, 2400, 3600)))
        t = d.times(m)
        kind = rng.integers(5)
        if kind == 0:
            part = np.sign(np.sin(2 * np.pi * rng.uniform(120, 900) * t)) * np.sign(np.sin(2 * np.pi * rng.uniform(1500, 5200) * t))
        elif kind == 1:
            hold = int(rng.integers(5, 24))
            part = np.repeat(rng.normal(size=m // hold + 1), hold)[:m]
        elif kind == 2:
            grain = rng.normal(size=int(rng.integers(90, 420)))
            part = np.tile(grain, m // len(grain) + 1)[:m]
        elif kind == 3:
            part = np.sin(2 * np.pi * (rng.uniform(400, 5000) * t + rng.uniform(-9000, 9000) * t ** 2))
        else:
            part = np.zeros(m)
        d.add(x, d.ends(part, 0.0004, 0.0004), at, rng.uniform(0.35, 1))
        at += m
    x = np.round(d.lowpass(x, 11000) * 12) / 12
    return d.peak(d.ends(d.highpass(x, 140), 0.001, 0.02), -6)


# ---- Tools ----

def fuse(number):
    """A contact snaps into place inside a metal box."""
    rng, n = d.dice("fuse", number), d.seconds(0.3)
    x = click(n, 1300, 7500, 0.009, rng) * 1.3 + modes(n, ((rng.uniform(1900, 2300), 0.5, 0.03), (rng.uniform(3300, 3900), 0.3, 0.02), (540, 0.4, 0.05)), rng)
    y = np.zeros(n)
    d.add(y, x, 40, 0.6)
    d.add(y, x + thud(n, 240, 130, 0.04, rng) * 0.8, d.seconds(rng.uniform(0.035, 0.06)))
    y += d.resonate(y, [(620, 10, 6), (1130, 8, 7)]) * 0.35
    return d.peak(d.ends(y, 0.0008, 0.08), -3)


def wrench(number):
    """Steel on steel, then the ratchet."""
    rng, n = d.dice("wrench", number), d.seconds(1.1)
    x = np.zeros(n)
    base = rng.uniform(1050, 1300)
    ring = modes(n, ((base, 1, 0.55), (base * 1.52, 0.7, 0.42), (base * 2.67, 0.6, 0.35), (base * 4.21, 0.35, 0.22), (base * 6.1, 0.2, 0.12)), rng, 0.01)
    d.add(x, ring + click(n, 1500, 9000, 0.012, rng) * 1.5 + thud(n, 210, 120, 0.05, rng) * 0.6, d.seconds(0.002))
    for k in range((6, 4, 8)[number - 1]):
        d.add(x, click(d.seconds(0.04), 2200, 8000, 0.008, rng) + modes(d.seconds(0.04), ((2700, 0.5, 0.02), (4100, 0.3, 0.015)), rng, 0.03), d.seconds(0.34 + k * 0.062 + rng.normal(0, 0.004)), 0.5)
    return d.peak(d.ends(x, 0.0008, 0.3), -4)


# ---- Voices ----

def scream(number):
    """Somebody is frightened. A voice under pressure jumps up, gets rough and breaks off. Women, men and one short gasp."""
    rng = d.dice("scream", number)
    kind = ("high", "low", "high", "low", "short", "high")[number - 1]
    length = {"high": rng.uniform(0.75, 1.15), "low": rng.uniform(0.45, 0.7), "short": 0.32}[kind]
    n = d.seconds(length)
    t = d.times(n)
    share = t / length
    top = {"high": rng.uniform(760, 980), "low": rng.uniform(330, 430), "short": 620}[kind]
    bend = np.interp(share, (0, 0.13, 0.55, 0.85, 1), (0.62, 1, rng.uniform(0.93, 1.04), 0.82, 0.6))
    hz = top * bend * (1 + 0.012 * d.wander(n, 30, rng) + 0.02 * d.wander(n, 7, rng))
    # Fear makes the vocal cords flutter 60 to 90 times a second.
    rough = 1 + (0.6 if kind != "short" else 0.3) * np.sin(2 * np.pi * np.cumsum(rng.uniform(60, 90) * (1 + 0.1 * d.wander(n, 12, rng))) / d.SR) * np.interp(share, (0, 0.25, 1), (0.1, 1, 0.8))
    voice = d.osc(hz, kind="saw") * rough + d.osc(hz / 2, kind="saw") * 0.22 * np.interp(share, (0, 0.6, 1), (0, 0.4, 1))
    breath = d.bandpass(rng.normal(size=n), 1200, 9000, 1)
    size = 1.17 if kind != "low" else 1.0
    out = np.zeros(n)
    for f, gain, q in ((830, 1.0, 4), (1420, 0.8, 6), (2850, 0.6, 8), (3900, 0.35, 9)):
        # The mouth opens at the start and closes at the end.
        out += d.moving(voice + breath * 0.35, f * size * np.interp(share, (0, 0.15, 0.8, 1), (0.72, 1, 0.97, 0.75)), q, "band") * gain
    out *= np.interp(share, (0, 0.05, 0.2, 0.75, 1), (0, 0.7, 1, 0.75, 0))
    out = d.drive(out / np.abs(out).max(), 1.7)
    out = np.concatenate((out, np.zeros(d.seconds(1.1))))
    out += d.mono(d.reverb(out, d.room(1.2, d.dice("scream street"), 0.03, 0.4, early=0.3, size=0.09)))[:len(out)] * 0.2
    return d.loud(d.ends(d.highpass(out, 180), 0.004, 0.5), -17, -2)


# ---- Interface: short, soft, in the key of the music ----

def small_room(x, length, wet):
    x = np.concatenate((x, np.zeros(d.seconds(length))))
    return x + d.mono(d.reverb(x, d.room(length, d.dice("interface"), 0.004, 0.7)))[:len(x)] * wet


def move():
    n = d.seconds(0.06)
    t = d.times(n)
    x = np.sin(2 * np.pi * d.note("A5") * t + 1.4 * np.exp(-t / 0.008) * np.sin(2 * np.pi * d.note("A5") * 2.01 * t)) * d.fall(n, 0.05, 0.0015)
    return d.peak(d.ends(small_room(x, 0.15, 0.12), 0.001, 0.05), -12)


def accept():
    x = np.zeros(d.seconds(0.42))
    d.add(x, bellnote(d.note("A4"), 0.3, 0.6), 0, 0.7)
    d.add(x, bellnote(d.note("D5"), 0.36, 0.7), d.seconds(0.055))
    d.add(x, click(d.seconds(0.03), 1500, 6000, 0.01, d.dice("accept")), 0, 0.25)
    return d.peak(d.ends(small_room(x, 0.4, 0.2), 0.001, 0.1), -8)


def back():
    x = np.zeros(d.seconds(0.36))
    d.add(x, bellnote(d.note("D5"), 0.24, 0.4), 0, 0.7)
    d.add(x, bellnote(d.note("G4"), 0.3, 0.4), d.seconds(0.055), 0.9)
    return d.peak(d.ends(small_room(d.lowpass(x, 3200), 0.3, 0.16), 0.001, 0.1), -10)


def message():
    """Somebody writes: three glass notes and the hum of a phone."""
    x = np.zeros(d.seconds(1.0))
    for at, name, level in ((0, "D5", 0.8), (0.11, "A5", 0.9), (0.22, "E5", 1.0)):
        d.add(x, bellnote(d.note(name), 0.7, 0.8), d.seconds(at), level)
    m = d.seconds(0.34)
    d.add(x, d.lowpass(d.osc(155, m, "square"), 420) * np.hanning(m) ** 0.4, 0, 0.16)
    return d.peak(d.ends(small_room(x, 0.7, 0.25), 0.001, 0.2), -8)


def warning():
    """You are about to lose: the same two notes twice, a half step apart, dark and muted."""
    x = np.zeros(d.seconds(1.1))
    for at, level in ((0, 1), (0.34, 0.85)):
        for shift, name in ((0, "Bb4"), (0.13, "A4")):
            m = d.seconds(0.17)
            tone = d.osc(d.note(name), m, "square") + 0.6 * d.osc(d.note(name) / 2, m, "saw")
            d.add(x, d.lowpass(tone, 1500) * d.adsr(m, 0.004, 0.09, 0.4, 0.05), d.seconds(at + shift), level)
    return d.peak(d.ends(small_room(x, 0.5, 0.22), 0.001, 0.2), -9)


def money():
    """A chip pays: the click of a counter, then two bright notes."""
    rng = d.dice("money")
    x = np.zeros(d.seconds(1.0))
    for k in range(7):
        d.add(x, click(d.seconds(0.02), 2500, 9000, 0.007, rng), d.seconds(k * 0.028), 0.5)
    for at, name in ((0.2, "F6"), (0.28, "A6")):
        d.add(x, bellnote(d.note(name), 0.75, 1.3), d.seconds(at))
    return d.peak(d.ends(small_room(x, 0.6, 0.22), 0.0005, 0.2), -8)


def heartbeat():
    """Two dull beats, 66 a minute. A loop."""
    rng = d.dice("heart")
    n = d.seconds(60 / 66)
    x = np.zeros(n)
    for at, level, high in ((0.02, 1.0, 66), (0.29, 0.72, 78)):
        m = d.seconds(0.26)
        d.wrap(x, thud(m, high, 41, 0.22, rng, 0.12) * d.adsr(m, 0.012, 0.2, 0.6, 0.1), d.seconds(at), level)
    return d.loud_loop(d.shape(x, [(24, -20), (40, 0), (110, 0), (400, -16), (2000, -50)]), -22)


def wide(x, length, wet, name):
    x = np.vstack((x, np.zeros((d.seconds(length), 2))))
    return x + d.reverb(x, d.room(length, d.dice(name), 0.02, 0.55))[:len(x)] * wet


def objective():
    """One goal is reached: D, A, E, high and hopeful."""
    rng = d.dice("objective")
    x = np.zeros((d.seconds(2.4), 2))
    for k, name in enumerate(("D4", "A4", "E5", "A5")):
        d.add(x, synth.bell(synth.key(name), 1.9, rng, 0.75, (k - 1.5) * 0.35), d.seconds(k * 0.09), 0.5)
    d.add(x, synth.pad([synth.key(name) for name in ("D3", "A3", "E4")], 0.9, rng, 700, 2.6, 0.05, 1.2, 5), 0, 0.5)
    return d.loud(d.ends(wide(x, 1.6, 0.4, "objective"), 0.002, 1.2), -17, -2)


def mission_done():
    """Bb, C, and then D major: the picture gets bright."""
    rng = d.dice("done")
    x = np.zeros((d.seconds(6.2), 2))
    for at, long, names, level in ((0, 0.5, ("Bb2", "F3", "Bb3", "D4", "F4"), 0.8), (0.55, 0.5, ("C3", "G3", "C4", "E4", "G4"), 0.9), (1.1, 3.4, ("D3", "A3", "D4", "F#4", "A4", "E5"), 1.0)):
        d.add(x, synth.pad([synth.key(k) for k in names], long, rng, 900, 3.2, 0.03, 0.9 if long < 1 else 1.6, 7, 0.16, "saw", 0.12), d.seconds(at), level)
        d.add(x, synth.bass(synth.key(names[0]) - 12, long, rng, 240, 4, 0.3), d.seconds(at), level * 0.7)
    d.add(x, synth.impact(rng, 3.6, 36.7), d.seconds(1.1), 0.55)
    d.add(x, synth.cymbal(2.6), d.seconds(1.1), 0.14)
    for k, name in enumerate(("A4", "D5", "F#5", "A5", "D6")):
        d.add(x, synth.bell(synth.key(name), 2.2, rng, 0.7, (k - 2) * 0.35), d.seconds(1.24 + k * 0.1), 0.42)
    return d.loud(d.ends(wide(x, 2.0, 0.35, "done"), 0.002, 2.4), -15, -1.5)


def mission_failed():
    """D minor with a wrong note, and the tape stops."""
    rng = d.dice("failed")
    n = d.seconds(5.0)
    t = d.times(n)
    slow = np.interp(t, (0, 1.3, 3.6, 5), (1, 1, 0.42, 0.3))
    x = np.zeros((n, 2))
    for name, level in (("D3", 1), ("A3", 0.8), ("Bb3", 0.6), ("F4", 0.6), ("D2", 0.9)):
        x += synth.stack(d.note(name) * slow, n, rng, 5, 0.17) * level
    x = d.moving(x, 260 + 2600 * np.exp(-t / 0.9), 0.8) * d.adsr(n, 0.01, 2.5, 0.35, 1.5, 3.4)[:, None] * 0.5
    d.add(x, synth.impact(rng, 4.5, 29), 0, 1.0)
    d.add(x, synth.snare(0.3, 1.0, 120), 0, 0.3)
    return d.loud(d.ends(wide(x, 2.2, 0.4, "failed"), 0.002, 2.6), -16, -1.5)


def music_hit():
    """The start of a chase: a rise of exactly one beat at 140, then the hit."""
    rng = d.dice("hit")
    beat = 60 / 140
    x = np.zeros((d.seconds(beat + 4.2), 2))
    rise = synth.riser(beat, rng, 500, 11000, "D4")
    d.add(x, rise / np.abs(rise).max(), 0, 0.5)
    d.add(x, synth.impact(rng, 3.8, 36.7), d.seconds(beat), 1.0)
    d.add(x, synth.snare(0.3, 1.0, 150), d.seconds(beat), 0.4)
    d.add(x, synth.cymbal(2.6), d.seconds(beat), 0.22)
    for name in ("D2", "D3", "Eb3", "A3"):
        d.add(x, synth.pad([synth.key(name)], 0.7, rng, 500, 5, 0.01, 1.8, 7, 0.2, "saw", 0.05), d.seconds(beat), 0.3)
    return d.loud(d.ends(x, 0.004, 2.5), -15, -1.5)


SOUNDS = {f"Step{k}": (lambda k=k: step(k)) for k in range(1, 9)}
SOUNDS |= {f"Run{k}": (lambda k=k: step(k, True)) for k in range(1, 5)}
SOUNDS |= {f"StepMetal{k}": (lambda k=k: step_metal(k)) for k in (1, 2, 3)}
SOUNDS |= {f"{name}{k}": (lambda f=f, k=k: f(k)) for name, f in (("Glitch", glitch), ("Fuse", fuse), ("Wrench", wrench)) for k in (1, 2, 3)}
SOUNDS |= {f"Scream{k}": (lambda k=k: scream(k)) for k in range(1, 7)}
SOUNDS |= {"PowerDown": lambda: power(False), "PowerUp": lambda: power(True), "Move": move, "Accept": accept, "Back": back, "Message": message, "Warning": warning, "Money": money, "Heartbeat": heartbeat,
           "Objective": objective, "MissionDone": mission_done, "MissionFailed": mission_failed, "MusicHit": music_hit}
LOOPS = {"Heartbeat"}
USES = ("ambience", "cars", "synth")
