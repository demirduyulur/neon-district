"""The soundtrack. One theme in D minor returns in every piece: lonely in the menu, as a memory in the calm city, at double speed in
the chase, in full size in the finale, and in F major in the credits.

All pieces are loops: what still rings at the end is laid over the start. The tempos are also in NeonAudio.cpp, which changes pieces on the beat.
Because nobody listens while this is written, tracks are mixed by measured loudness (LUFS) instead of by ear.
"""
import numpy as np
from scipy import signal

import dsp as d
import synth as s
from synth import chord, key, near

# (beat, length in beats, note), 8 bars
THEME = [(0, 3, "A4"), (3, 1, "D5"), (4, 2, "C5"), (6, 1, "Bb4"), (7, 1, "A4"), (8, 3, "Bb4"), (11, 1, "G4"), (12, 2, "A4"), (14, 2, "E5"),
         (16, 3, "F5"), (19, 1, "E5"), (20, 2, "C5"), (22, 2, "A4"), (24, 2, "Bb4"), (26, 1, "G4"), (27, 1, "D5"), (28, 2, "D5"), (30, 2, "C#5")]
THEME_CHORDS = ("Dmadd9", "Bbmaj7", "Gm9", "A7sus4", "Dmadd9", "F/C", "Ebmaj7", "A7")
# The same shape in F major, for the way home
HOME = [(0, 3, "C5"), (3, 1, "F5"), (4, 2, "E5"), (6, 1, "D5"), (7, 1, "C5"), (8, 3, "D5"), (11, 1, "Bb4"), (12, 2, "C5"), (14, 2, "G5"),
        (16, 3, "A5"), (19, 1, "G5"), (20, 2, "E5"), (22, 2, "C5"), (24, 2, "D5"), (26, 1, "Bb4"), (27, 1, "F5"), (28, 2, "F5"), (30, 2, "E5")]
HOME_CHORDS = ("F", "C/E", "Bbadd9", "C", "Dm7", "Am7", "Bbmaj7", "C7")

BANDS = np.array([31.5, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000])
# How loud every octave should be, in dB: like well-mastered electronic music, and darker for the quiet pieces
CLEAR = np.array([-6, 0, 0, -2, -4, -6, -8, -11, -15, -22])
DARK = np.array([-5, 0, 0, -2, -4.5, -8, -11.5, -15, -19, -26])


class Song:
    def __init__(self, name, bpm, bars, tail=10.0):
        self.rng = d.dice("song", name)
        self.beat, self.bars = 60 / bpm, bars
        self.n = d.seconds(bars * 4 * self.beat)
        self.total = self.n + d.seconds(tail)
        self.mix, self.hall, self.kicks = self.track(), self.track(), []

    def track(self):
        return np.zeros((self.total, 2))

    def put(self, track, x, bar, beat=0.0, gain=1.0):
        d.add(track, x, (bar * 4 + beat) * self.beat * d.SR, gain)

    def kick(self, track, x, bar, beat=0.0, gain=1.0):
        self.kicks.append((bar * 4 + beat) * self.beat)
        self.put(track, x, bar, beat, gain)

    def join(self, track, loudness, wet=0.0, duck=0.0, echo=0.0, back=0.16, low=None, repeat=0.75, feedback=0.4):
        """Brings a track to its loudness in the mix. wet: share for the hall. duck: how far it steps back at every kick. echo: share of repeats, every repeat beats"""
        if low:
            track = d.highpass(track, low)
        if echo:
            track = track + d.echo(track, repeat * self.beat, feedback, 4200) * echo
        track = track * d.db(loudness - d.lufs(track[:self.n]))
        if duck:
            track = track * s.pump(self.total, self.kicks, duck, back)[:, None]
        self.mix += track
        if wet:
            self.hall += track * wet

    def finish(self, room_length=3.2, bright=0.4, duck=0.0):
        tail = d.reverb(d.highpass(self.hall, 170), d.room(room_length, d.dice("hall", room_length), 0.028, bright, low=0.8))[:self.total]
        if duck:
            tail = tail * s.pump(self.total, self.kicks, duck, 0.2)[:, None]
        return d.folded(self.mix + tail, self.n)


def balance(x, goal):
    """What each octave needs to come closer to the goal, as points for shape()."""
    f, power = signal.welch(x.mean(1), d.SR, nperseg=32768)
    level = np.array([10 * np.log10(power[(f >= hz / 2 ** 0.5) & (f < hz * 2 ** 0.5)].sum() + 1e-12) for hz in BANDS])
    away = goal - level
    return list(zip(BANDS, np.clip(0.7 * (away - away[1:7].mean()), -5, 5)))


def clean(x):
    """No rumble, and bass only in the middle, or it gets weak on small speakers. x: a loop"""
    middle, side = x.mean(1), (x[:, 0] - x[:, 1]) / 2
    middle, side = d.shape(middle, [(18, -60), (30, 0)]), d.shape(side, [(60, -50), (160, 0)])
    return np.stack((middle + side, middle - side), 1)


def master(x, loudness, goal, glue=2.0, warm=1.0):
    """Clears up the spectrum, glues everything together, sets the loudness. x: a loop. The compressor hears the end before the start."""
    n, lead = len(x), d.seconds(3)
    x = clean(x)
    x = d.shape(x, balance(x, goal))
    y = np.concatenate((x[-lead:], x, x[:lead]))
    y = y * d.db(-16 - d.lufs(y))
    y = d.compress(y, -15, glue, 0.03, 0.22, 8, key=d.highpass(y.mean(1), 90))
    if warm:
        y = d.drive(y, 0.55 * warm)
    y = y[lead:lead + n]
    return d.loud_loop(y, loudness, -1.3)


def arpeggio(song, track, chords, pattern, make, bars_each=1, start=0, step=0.25, long=0.22, loud=None, octave=0):
    """pattern: which chord note plays in each step, None is a rest. Numbers beyond the chord go up an octave."""
    count = round(4 / step)
    for index, name in enumerate(chords):
        notes = near(chord(name)[1], 62 + octave)
        for bar in range(bars_each):
            for k in range(count):
                which = pattern[(bar * count + k) % len(pattern)]
                if which is None:
                    continue
                m = notes[which % len(notes)] + 12 * (which // len(notes))
                level = (loud[k % len(loud)] if loud else 1) * song.rng.uniform(0.85, 1)
                song.put(track, make(m, long * song.beat, k), start + index * bars_each + bar, k * step, level)


def melody(song, track, notes, start, up=0, gain=1.0, **settings):
    """notes: [(beat, length in beats, name), ...]"""
    played = [(at * song.beat, long * song.beat * 0.96, key(name) + up, 0.85 + 0.15 * (long > 1)) for at, long, name in notes]
    song.put(track, s.line(played, song.rng, **settings), start, 0, gain)


# ---- The pieces ----

def menu():
    """72 beats a minute, 32 bars. Rain on glass, a district below, one lonely voice."""
    song = Song("menu", 72, 32, 12)
    rng = song.rng
    opening = ("Dmadd9", "Dmadd9", "Bbmaj7", "Bbmaj7", "Gm9", "Gm9", "A7sus4", "A7sus4")
    chords = opening + THEME_CHORDS + THEME_CHORDS + ("Bbmaj7", "Bbmaj7", "Gm9", "Gm9", "Ebmaj7#11", "Ebmaj7#11", "A7sus4", "A")

    pads = song.track()
    for bar, name in enumerate(chords):
        strong = 1.0 if bar < 8 or bar >= 24 else 1.35
        song.put(pads, s.pad(near(chord(name)[1], 60), 4 * song.beat, rng, 850 * strong, 1.9, 0.9, 3.0, 7, 0.15), bar)
    song.join(d.chorus(pads, 0.31, 0.003, 0.011, 0.55), -22, wet=0.55, low=120)

    air = song.track()
    for start, names in ((0, ("D5", "A5")), (8, ("D5", "F5")), (16, ("D5", "A5", "E6")), (24, ("D5", "Bb5"))):
        song.put(air, s.choir([key(n) for n in names], 7.4 * 4 * song.beat, rng, "u", 5.0, 5.0), start)
    song.join(air, -33, wet=0.9, low=350)

    deep = song.track()
    song.put(deep, s.drone(key("D2"), 31 * 4 * song.beat, rng, 170), 0)
    song.join(deep, -27, wet=0.15)
    low = song.track()
    for bar, name in enumerate(chords):
        root = chord(name)[0]
        root = root + 12 if root < 27 else root
        if bar < 8 or bar >= 24:
            if bar % 2 == 0:
                song.put(low, s.bass(root, 7.4 * song.beat, rng, 190, 0.8, 1.2, 0.1, 1.2, 0.9, "warm", release=0.4), bar)
        elif bar < 16:
            song.put(low, s.bass(root, 3.4 * song.beat, rng, 210, 1.5, 0.8, 0.1, 1.3, 0.9, "warm", release=0.3), bar)
            song.put(low, s.bass(root, 0.45 * song.beat, rng, 210, 1.5, 0.3, 0.1, 1.3, 0.9, "warm"), bar, 3.5, 0.7)
        else:
            for k in range(8):
                song.put(low, s.bass(root + (12 if k in (3, 7) else 0), 0.42 * song.beat, rng, 260 + 30 * (bar - 16), 4, 0.16, 0.22, 1.7, 0.7, accent=1.0 if k % 4 == 0 else 0.6), bar, k * 0.5, 1 if k % 4 == 0 else 0.75)
    song.join(low, -21.5)

    drums = song.track()
    big, room = s.kick(0.85, 43, 0.5), s.snare(0.3, 0.8, 168)
    for bar in range(16, 24):
        song.kick(drums, big, bar, 0)
        song.kick(drums, big, bar, 2.75 if bar % 2 else 0.75, 0.7)
        song.put(drums, room, bar, 2, 0.62)
    for k, (hz, side) in enumerate(((165, -0.6), (165, -0.4), (124, 0), (124, 0.2), (92, 0.5), (92, 0.6))):
        song.put(drums, s.tom(hz, side), 23, 2.5 + k * 0.25, 0.7 + 0.05 * k)
    for bar in (0, 8, 16, 24):
        song.put(drums, s.impact(rng, 6.0, 36.7), bar, 0, 0.55 if bar in (0, 16) else 0.32)
    song.put(drums, s.cymbal(3.4), 16, 0, 0.16)
    song.put(drums, s.riser(4 * song.beat, rng, 260, 6000), 15, 0, 0.13)
    song.put(drums, s.riser(8 * song.beat, rng, 200, 3500), 30, 0, 0.07)
    song.join(drums, -22, wet=0.32)

    hats = song.track()
    for bar in range(16, 24):
        for k in range(8):
            song.put(hats, s.hat(0.05 if k % 4 != 2 else 0.22, k % 3), bar, k * 0.5, rng.uniform(0.5, 0.8))
    song.join(hats, -33, wet=0.2)

    notes = song.track()
    glass = lambda m, long, k: s.pluck(m, long, rng, 800, 4.5, 0.12, 0.3, "saw", 0.5 * np.sin(k * 1.7))
    arpeggio(song, notes, THEME_CHORDS, (0, 2, 1, 3, 2, 4, 3, 1), glass, start=8, step=0.5, long=0.4, octave=12)
    arpeggio(song, notes, THEME_CHORDS, (0, 2, 4, 1, 3, 5, 2, 4, 6, 3, 5, 2, 4, 1, 3, 2), glass, start=16, step=0.25, long=0.2, octave=12)
    arpeggio(song, notes, ("Bbmaj7", "Bbmaj7", "Gm9", "Gm9"), (0, None, 2, None, 4, None, 3, None), glass, start=24, step=0.5, long=0.4, octave=12)
    song.join(notes, -29, wet=0.35, echo=0.5, duck=0.25, low=250)

    far = song.track()
    for at, name in ((2, "A5"), (3.5, "D6"), (10, "C6"), (11, "Bb5"), (12, "A5"), (18, "Bb5"), (19.5, "G5"), (26, "A5"), (28, "E6"), (98, "F6"), (100, "D6"), (106, "Bb5"), (108, "A5"), (114, "G5"), (116, "D6"), (122, "E6"), (124, "C#6")):
        song.put(far, s.bell(key(name), 3.4, rng, 0.6, rng.uniform(-0.6, 0.6)), 0, at)
    song.join(far, -31, wet=0.8, echo=0.6, repeat=1.5, feedback=0.5)

    voice = song.track()
    melody(song, voice, THEME, 8, cutoff=1150, sweep=1.7, attack=0.14, glide=0.07, vibrato=0.2, octave=0.4, release=1.2, voices=3, open_time=0.8)
    melody(song, voice, THEME, 16, cutoff=1600, sweep=2.0, attack=0.09, glide=0.05, vibrato=0.22, octave=0.55, release=1.0, voices=5, open_time=0.8)
    melody(song, voice, THEME, 16, 12, 0.35, cutoff=2200, sweep=1.6, attack=0.12, glide=0.05, vibrato=0.22, release=1.0, voices=3)
    song.join(voice, -20.5, wet=0.5, echo=0.25, repeat=0.75, low=140)
    return master(song.finish(4.6, 0.45), -17, DARK)


def calm():
    """84 beats a minute, 56 bars. Walking through the rain with nowhere to be."""
    song = Song("calm", 84, 56, 10)
    rng = song.rng
    first = ("Fmaj9", "Am7", "Dm9", "Bbmaj9", "Gm9", "C7sus4", "Fmaj9", "Dm9")
    second = ("Bbmaj9", "Am7", "Gm9", "C7sus4", "Bbmaj9", "Am7", "Dm9", "Dm9")
    middle = ("Gm9", "Dm9", "Ebmaj7", "Bbmaj9", "Gm9", "Dm9", "Ebmaj7", "A7sus4")
    chords = first + first + first + second + second + middle + first
    late = lambda beat: beat + (0.045 if round(beat * 4) % 2 else 0)  # a lazy swing

    pads = song.track()
    for bar, name in enumerate(chords):
        song.put(pads, s.pad(near(chord(name)[1], 60), 4 * song.beat, rng, 750 if bar < 8 or 40 <= bar < 48 else 950, 1.7, 0.7, 2.2, 5, 0.16, "warm" if bar % 2 else "saw"), bar)
    song.join(d.chorus(pads, 0.4, 0.0035, 0.012, 0.6), -24, wet=0.45, duck=0.22, low=130)

    piano = song.track()
    figures = (((0, 1.4, 0.8), (1.5, 0.4, 0.45), (2.75, 1.0, 0.6)), ((0, 2.2, 0.75), (2.5, 1.2, 0.55)), ((0, 0.9, 0.8), (1.75, 1.9, 0.6)), ((0.0, 1.4, 0.7), (1.5, 1.6, 0.6), (3.5, 0.4, 0.4)))
    for bar, name in enumerate(chords):
        notes = near(chord(name)[1], 64)
        for at, long, level in figures[(bar + bar // 4) % 4]:
            for k, m in enumerate(notes):
                song.put(piano, s.keys(m, long * song.beat, rng, level * rng.uniform(0.85, 1), (k - 2) * 0.12, 0.7), bar, late(at) + k * 0.012)
    # Old tape: the pitch swims a little.
    song.join(d.chorus(piano, 0.7, 0.0012, 0.006, 0.4, 1), -24, wet=0.3, echo=0.12, low=150)

    low = song.track()
    for bar, name in enumerate(chords):
        root = chord(name)[0]
        root = root + 12 if root < 28 else root
        if bar < 8 or 40 <= bar < 48:
            song.put(low, s.bass(root, 3.6 * song.beat, rng, 170, 1, 0.6, 0.05, 1.0, 1.0, "warm", release=0.25), bar, 0, 0.8)
        else:
            up = chord(chords[(bar + 1) % len(chords)])[0]
            up = (up + 12 if up < 28 else up) - 1
            for at, long, m, level in ((0, 1.3, root, 1), (1.5, 0.4, root, 0.7), (2.5, 0.9, root + 7, 0.8), (3.5, 0.42, up if bar % 4 == 3 else root + 12, 0.65)):
                song.put(low, s.bass(m, long * song.beat, rng, 260, 2.2, 0.2, 0.1, 1.2, 0.9, "warm", release=0.06), bar, late(at), level)
    song.join(low, -23)

    drums, tops = song.track(), song.track()
    soft, dull = s.kick(0.45, 46, 0.3), d.lowpass(s.snare(0.16, 0.5, 178), 7500, 1)
    for bar in range(8, 56):
        if 40 <= bar < 47:
            if bar % 2 == 0:
                song.put(tops, s.rim(), bar, 2, 0.35)
            continue
        fill = bar % 8 == 7
        for at, level in ((0, 1), (1.75 if bar % 2 else 2.5, 0.7)) + (((3.25, 0.5),) if bar % 4 == 2 else ()):
            song.kick(drums, soft, bar, late(at), level)
        for at in (1, 3):
            song.put(drums, dull, bar, at + 0.01, 0.42)
        song.put(tops, s.rim(), bar, late(2.75 if bar % 2 else 3.75), 0.2)
        for k in range(16):
            if k % 2 == 0:
                song.put(tops, s.hat(0.045 if k % 8 != 6 else 0.2, k % 3), bar, k / 4, (0.34 if k % 4 else 0.22) * rng.uniform(0.75, 1))
            song.put(tops, s.shaker(k % 4), bar, late(k / 4) - 0.02, (0.2 if k % 4 == 2 else 0.1) * rng.uniform(0.7, 1))
        if fill:
            for k, at in enumerate((2.5, 3.0, 3.25, 3.5)):
                song.put(drums, s.tom((150, 128, 110, 92)[k], (-0.5, -0.1, 0.2, 0.5)[k]), bar, at, 0.26)
    song.join(drums, -23.5, wet=0.12)
    song.join(tops, -28.5, wet=0.25)

    notes = song.track()
    drop = lambda m, long, k: s.pluck(m, long, rng, 950, 3.5, 0.1, 0.25, "square", 0.6 * np.sin(k * 2.1), release=0.2)
    arpeggio(song, notes, first, (0, None, 2, None, 4, None, 3, 1), drop, start=16, step=0.5, long=0.3, octave=12)
    arpeggio(song, notes, second + second, (0, 2, 4, None, 3, None, 1, None, 2, None, 4, 3, None, 1, None, None), drop, start=24, step=0.25, long=0.2, octave=12)
    arpeggio(song, notes, middle, (0, 1, 2, 3, 4, 3, 2, 1), drop, start=40, step=0.5, long=0.45, octave=12)
    song.join(notes, -33, wet=0.4, echo=0.55, low=300)

    # The theme, only remembered
    far = song.track()
    for at, long, name in THEME[:9]:
        song.put(far, s.bell(key(name) + 12, 3.2, rng, 0.45, 0.3 * np.sin(at)), 40, at)
    for at, name in ((4, "C6"), (6, "A5"), (13, "E6"), (22, "D6"), (28, "G5"), (30, "A5"), (196, "C6"), (199, "E6"), (206, "E6"), (213, "D6"), (220, "A5")):
        song.put(far, s.bell(key(name), 3.0, rng, 0.4, rng.uniform(-0.7, 0.7)), 0, at)
    song.join(far, -33, wet=0.8, echo=0.5, repeat=1.5, feedback=0.45)

    voice = song.track()
    tune = [(1, 1, "D5"), (2, 1.5, "F5"), (3.5, 0.5, "G5"), (4, 2, "E5"), (6, 1, "C5"), (7, 1, "D5"), (8, 3, "A4"), (11, 1, "Bb4"), (12, 1.5, "C5"), (13.5, 0.5, "D5"), (14, 2, "G4"),
            (17, 1, "D5"), (18, 1.5, "A5"), (19.5, 0.5, "G5"), (20, 1.5, "G5"), (21.5, 0.5, "E5"), (22, 2, "C5"), (24, 1, "D5"), (25, 0.5, "E5"), (25.5, 2.5, "F5"), (28, 3, "E5")]
    answer = [(33, 1, "D5"), (34, 1, "F5"), (35, 1, "A5"), (36, 2, "G5"), (38, 1, "E5"), (39, 1, "C5"), (40, 2.5, "D5"), (42.5, 0.5, "C5"), (43, 1, "Bb4"), (44, 3, "C5"),
              (49, 0.5, "F5"), (49.5, 0.5, "G5"), (50, 1.5, "A5"), (51.5, 0.5, "C6"), (52, 2, "A5"), (54, 1, "G5"), (55, 1, "E5"), (56, 1.5, "F5"), (57.5, 0.5, "E5"), (58, 4.5, "D5")]
    melody(song, voice, tune + answer, 24, cutoff=1300, sweep=1.3, attack=0.05, glide=0.045, vibrato=0.17, spread=0.06, kind="warm", release=0.7, voices=3, octave=0.15, open_time=0.4)
    song.join(voice, -25, wet=0.5, echo=0.35, repeat=1.0, low=180)

    # Dust and rain behind everything
    dust = d.noise(song.n, [(200, -30), (900, -10), (3000, 0), (7000, -6), (14000, -20)], rng, 2, 0.0)
    song.mix[:song.n] += dust * d.db(-52)
    return master(song.finish(3.4, 0.45), -18, DARK, 1.7, 0.9)


def tension():
    """96 beats a minute, 40 bars, two layers. Do not breathe. The second layer comes in when somebody gets suspicious."""
    song = Song("tension", 96, 40, 10)
    rng = song.rng
    colors = (("D3", "A3", "Eb4"), ("D3", "Bb3", "Eb4"), ("D3", "G3", "C#4"), ("D3", "Ab3", "Eb4"), ("D3", "A3", "F4"))
    pads = song.track()
    for part in range(10):
        song.put(pads, s.pad([key(n) for n in colors[part % 5]], 15 * song.beat, rng, 450, 2.6, 3.0, 4.0, 5, 0.2, swell=0.8), part * 4)
    song.join(d.chorus(pads, 0.2, 0.004, 0.014, 0.6), -26, wet=0.6, low=110)
    deep = song.track()
    song.put(deep, s.drone(key("D2"), 39 * 4 * song.beat, rng, 150, 0.35), 0)
    song.join(deep, -24, wet=0.1)

    pulse = song.track()
    steps = (0, None, 0, 0, None, 0, None, 1, 0, None, 0, None, 0, 0, None, -2)
    for bar in range(40):
        if bar % 20 in (18, 19):
            continue
        open_ = 230 + 240 * (0.5 - 0.5 * np.cos(2 * np.pi * bar / 20))
        for k, step in enumerate(steps):
            if step is not None:
                song.put(pulse, s.bass(38 + step, 0.17 * song.beat, rng, open_, 2.4, 0.07, 0.35, 1.4, 0.7, accent=1 if k % 8 == 0 else 0.55), bar, k / 4, 1 if k % 8 == 0 else 0.6)
    song.join(pulse, -24, wet=0.06)

    heart = song.track()
    dull = d.lowpass(s.kick(0.35, 41, 0.34), 400)
    for bar in range(40):
        song.kick(heart, dull, bar, 0, 1)
        song.kick(heart, dull, bar, 0.75, 0.65)
    song.join(heart, -28)

    ticks = song.track()
    for bar in range(4, 40):
        for k in range(16):
            if (k * 5 + bar) % 7 < 3 or k % 4 == 2:
                song.put(ticks, s.hat(0.028, k % 3), bar, k / 4, (0.3 if k % 4 == 2 else 0.14) * rng.uniform(0.6, 1))
        if bar % 4 == 1:
            song.put(ticks, s.rim(), bar, 2.75, 0.25)
    song.join(ticks, -32, wet=0.3)

    # Metal somewhere in the dark
    metal = song.track()
    for bar, beat in ((2, 1.5), (7, 3), (11, 0.5), (15, 2.5), (18, 0), (22, 3.5), (27, 1), (31, 2), (35, 0.5), (38, 2)):
        m = rng.choice((62, 63, 69, 73))
        song.put(metal, s.bell(m, 4.0, rng, 0.9, rng.uniform(-0.8, 0.8), 2.76) + s.bell(m + 1, 4.0, rng, 0.6, rng.uniform(-0.8, 0.8), 4.13) * 0.6, bar, beat)
    song.join(metal, -30, wet=1.0, echo=0.4, repeat=1.5)
    # Backwards: something comes closer and is gone.
    ghosts = song.track()
    for bar in (3, 9, 17, 25, 33):
        sound = s.choir([key("Eb5"), key("D5"), key("A4")], 0.6, rng, "o", 0.02, 3.2)[::-1]
        song.put(ghosts, sound * np.linspace(0, 1, len(sound))[:, None] ** 2, bar, 4 - len(sound) / d.SR / song.beat)
    song.join(ghosts, -33, wet=0.7)
    base = song.finish(4.8, 0.4)

    high = Song("tension high", 96, 40, 10)
    high.kicks = []
    strings = high.track()
    figure = ("D4", "D4", "Eb4", "D4", "D4", "F4", "Eb4", "D4", "D4", "D4", "Eb4", "D4", "Ab4", "G4", "F4", "Eb4")
    for bar in range(40):
        for k in range(16):
            m = key(figure[k]) + (0 if (bar // 4) % 2 == 0 else 12 if k % 8 == 0 else 0)
            loud = (1 if k % 4 == 0 else 0.55) * (0.7 + 0.3 * np.sin(np.pi * (bar % 8) / 8))
            high.put(strings, s.pluck(m, 0.2 * high.beat, rng, 1400, 2.6, 0.06, 0.2, "saw", 0.35 * (-1) ** k, 0.12), bar, k / 4, loud)
    high.join(strings, -25, wet=0.3, low=180)
    shiver = high.track()
    for part, names in enumerate((("A5", "Bb5"), ("A5", "Eb6"), ("G5", "Ab5"), ("A5", "Bb5"), ("C#6", "D6"))):
        x = s.pad([key(n) for n in names], 31 * high.beat, rng, 1900, 1.8, 2.0, 2.0, 5, 0.24, swell=0.95)
        x = x * (0.62 + 0.38 * np.sin(2 * np.pi * 8.2 * d.times(len(x))))[:, None]
        high.put(shiver, x, part * 8)
    high.join(shiver, -31, wet=0.6, low=500)
    drums = high.track()
    for bar in range(40):
        for at, hz, side, level in ((0, 82, 0, 1), (0.75, 98, -0.4, 0.5), (1.5, 82, 0.3, 0.7), (2.25, 110, 0.5, 0.45), (3, 98, -0.3, 0.6), (3.5, 82, 0, 0.5)):
            high.kick(drums, s.tom(hz, side), bar, at, level)
        if bar % 4 == 3:
            for k in range(6):
                high.put(drums, s.tom(150 - 11 * k, 0.6 - 0.24 * k), bar, 2.5 + k * 0.25, 0.5 + 0.08 * k)
        if bar % 8 == 0:
            high.put(drums, s.impact(rng, 4.0, 36.7), bar, 0, 0.8)
    high.join(drums, -22, wet=0.25)
    return layers(base, high.finish(3.4, 0.4), -18, DARK)


def layers(base, high, loudness, goal):
    """Masters two layers so that both together have the right loudness, and the first one alone still sounds finished."""
    base, high = clean(base), clean(high)
    points = balance(base + high, goal)
    base, high = d.shape(base, points), d.shape(high, points)
    both = d.db(-16 - d.lufs(base + high))
    base, high = base * both, high * both
    n, lead = len(base), d.seconds(3)
    ring = lambda x: np.concatenate((x[-lead:], x, x[:lead]))
    key_ = np.abs(ring(d.highpass((base + high).mean(1), 90)))
    # The same hand on both: gain that comes from the sum
    level = 20 * np.log10(d._follow(key_, 1 - np.exp(-1 / (0.02 * d.SR)), 1 - np.exp(-1 / (0.2 * d.SR))) + 1e-7)
    gain = d.db(np.clip(level + 14, 0, None) * (1 / 2.2 - 1))[lead:lead + n, None]
    base, high = d.drive(base * gain, 0.7), d.drive(high * gain, 0.7)
    total = d.db(loudness - d.lufs(base + high))
    base, high = base * total, high * total
    for _ in range(3):
        limited = d.limit(ring(base + high), -1.3)[lead:lead + n]
        ratio = np.clip(np.abs(limited).max(1) / (np.abs(base + high).max(1) + 1e-9), 0, 1)
        ratio = np.minimum(ratio, d.db(-1.3) / np.maximum(np.abs(base).max(1), 1e-9))
        smooth = 1 - d._highest(ring(1 - ratio), 96)[lead:lead + n]
        smooth = d.lowpass(ring(smooth), 200, 1)[lead:lead + n].clip(0, 1)[:, None]
        base, high = base * smooth, high * smooth
    top = max(np.abs(base).max(), np.abs(high).max(), np.abs(base + high).max())
    return base * min(1, d.db(-1.3) / top), high * min(1, d.db(-1.3) / top)


def chase():
    """140 beats a minute, 72 bars, two layers. The bass runs, the kick runs behind it."""
    song = Song("chase", 140, 72, 9)
    rng = song.rng
    ride = ("Dm", "Dm", "Dm", "Dm", "Bb", "Bb", "C", "C", "Dm", "Dm", "Dm", "Dm", "Gm", "Gm", "Eb", "A")
    lift = ("Dm", "Dm", "Bb", "Bb", "F", "F", "C", "C", "Dm", "Dm", "Bb", "Bb", "Gm", "Gm", "A", "A")
    hole = ("Bb", "Bb", "C", "C", "Dm", "Dm", "Eb", "A")
    push = ("Gm", "Gm", "Eb", "Eb", "Dm", "Dm", "A", "A", "Gm", "Gm", "Eb", "Eb", "Bb", "C", "A", "A")
    top = ("Dm", "Dm", "F", "F", "Gm", "Gm", "Bb", "Bb", "Dm", "Dm", "C", "C", "Eb", "Eb", "A", "A")
    chords = ride + lift + hole + push + top
    quiet = range(32, 40)

    drums = song.track()
    hard, crack = s.kick(1.0, 48, 0.27), s.snare(0.2, 1.0, 192)
    for bar in range(72):
        if bar in quiet:
            if bar < 38:
                song.kick(drums, hard, bar, 0, 0.8)
            continue
        for beat in range(4):
            song.kick(drums, hard, bar, beat)
        song.put(drums, crack, bar, 1, 0.6)
        song.put(drums, crack, bar, 3, 0.6)
        if bar % 8 == 7:
            for k in range(6):
                song.put(drums, crack, bar, 2.5 + k * 0.25, 0.25 + 0.06 * k)
    for k in range(16):
        # The snare rolls out of the hole.
        song.put(drums, crack, 38 + k // 8, (k % 8) * 0.5, 0.1 + 0.028 * k)
        if k >= 8:
            song.put(drums, crack, 39, (k - 8) * 0.5 + 0.25, 0.1 + 0.03 * k)
    song.join(drums, -17, wet=0.05)

    hats = song.track()
    for bar in range(72):
        if bar in quiet:
            continue
        for k in range(16):
            song.put(hats, s.hat(0.032, k % 4), bar, k / 4, (0.55 if k % 4 == 2 else 0.24) * rng.uniform(0.8, 1))
    for bar in (0, 16, 40, 56):
        song.put(hats, s.cymbal(2.6), bar, 0, 0.9)
    song.join(hats, -25, wet=0.08)

    low = song.track()
    run = (None, 0, 0, 12, None, 0, 0, 0, None, 0, 12, 0, None, 0, 0, 12)
    for bar, name in enumerate(chords):
        root = chord(name)[0] + (12 if chord(name)[0] < 28 else 0)
        section = 0.5 - 0.5 * np.cos(2 * np.pi * (bar % 16) / 16)
        dark = 150 + 60 * (bar - 32) if bar in quiet else 420 + 480 * section
        for k in range(16):
            step = run[k] if bar not in quiet else 0
            if step is None:
                continue
            loud = 1.0 if k % 4 == 1 else 0.8
            song.put(low, s.bass(root + step, 0.21 * song.beat, rng, dark, 4.6, 0.055, 0.32, 2.2, 0.75, accent=loud, release=0.012), bar, k / 4, loud)
    grit = d.bandpass(d.drive(low / np.abs(low).max(), 5), 350, 3200, 1)
    song.join(low, -17, duck=0.55, back=0.09)
    song.join(grit, -23.5, wet=0.05, duck=0.6, back=0.1)

    pads = song.track()
    for bar in range(0, 72, 2):
        for half in ((0, 1) if chords[bar] != chords[bar + 1] else (0,)):
            long = 4 if chords[bar] != chords[bar + 1] else 8
            song.put(pads, s.pad(near(chord(chords[bar + half])[1], 57), long * song.beat, rng, 1900 if bar in quiet else 1400, 2.0, 0.05, 0.5, 7, 0.18), bar + half)
    song.join(pads, -24, wet=0.3, duck=0.75, back=0.15, low=160)

    hits = song.track()
    for bar, name in enumerate(chords):
        if bar in quiet or bar % 4 not in (0, 3):
            continue
        for at, level in (((0, 1), (0.75, 0.7)) if bar % 4 == 0 else ((2.5, 0.7), (3.25, 1))):
            m = near(chord(name)[1], 50)
            song.put(hits, s.pad([m[0], m[0] + 12, m[1]], 0.3 * song.beat, rng, 1000, 5, 0.004, 0.35, 7, 0.22, swell=0.1), bar, at, level)
    song.join(hits, -23, wet=0.35, low=110)

    moves = song.track()
    for bar, bars, level in ((14, 2, 0.5), (30, 2, 0.6), (36, 4, 1.0), (54, 2, 0.6), (70, 2, 0.7)):
        song.put(moves, s.riser(bars * 4 * song.beat, rng, 300, 10000, "D3" if bars == 4 else None), bar, 0, level)
    for bar in (0, 16, 32, 40, 56):
        song.put(moves, s.impact(rng, 4.0, 36.7), bar, 0, 1.0 if bar in (32, 40) else 0.7)
    song.join(moves, -26, wet=0.2)
    base = song.finish(2.4, 0.45, duck=0.5)

    high = Song("chase high", 140, 72, 9)
    high.kicks = song.kicks
    more = high.track()
    for bar in range(72):
        if bar in quiet:
            for at, hz, side in ((0.5, 124, -0.5), (1.25, 110, 0.3), (1.75, 98, 0.6), (2.5, 124, -0.3), (3, 98, 0.2), (3.5, 82, 0)):
                high.put(more, s.tom(hz, side), bar, at, 0.8)
            continue
        for beat in range(4):
            high.put(more, s.hat(0.17, 5), bar, beat + 0.5, 0.75)
        for at in (0.75, 2.25, 2.75) if bar % 2 else (1.75, 3.75):
            high.put(more, crack, bar, at, 0.16)
        for beat in (1, 3):
            high.put(more, s.clap(), bar, beat, 0.5)
        if bar % 4 == 3:
            for k, hz in enumerate((165, 139, 124, 110, 98, 82)):
                high.put(more, s.tom(hz, -0.6 + 0.24 * k), bar, 2.5 + k * 0.25, 0.75)
    high.join(more, -21.5, wet=0.1)

    run_up = high.track()
    spark = lambda m, long, k: s.pluck(m, long, rng, 1700, 4.0, 0.07, 0.35, "saw", 0.7 * (-1) ** k, release=0.05)
    arpeggio(high, run_up, chords, (0, 1, 2, 3, 2, 1, 3, 4, 0, 2, 1, 3, 5, 4, 3, 1), spark, step=0.25, long=0.18, octave=10, loud=(1, 0.6, 0.75, 0.6))
    high.join(run_up, -26, wet=0.25, duck=0.5, echo=0.3, low=280)

    voice = high.track()
    riff = [(0, 0.7, "D5"), (0.75, 0.2, "D5"), (1, 0.45, "C5"), (1.5, 0.45, "A4"), (2, 0.45, "C5"), (2.5, 0.45, "D5"), (3, 0.45, "F5"), (3.5, 0.45, "E5"),
            (4, 0.7, "D5"), (4.75, 0.2, "D5"), (5, 0.45, "C5"), (5.5, 0.45, "A4"), (6, 0.95, "G4"), (7, 0.45, "Eb5"), (7.5, 0.45, "D5")]
    turn = [(0, 1.9, "F5"), (2, 0.9, "D5"), (3, 0.9, "Bb4"), (4, 1.9, "E5"), (6, 0.9, "G5"), (7, 0.9, "E5")]
    settings = dict(cutoff=2200, sweep=2.2, attack=0.006, glide=0.018, vibrato=0.2, spread=0.13, release=0.12, voices=5, octave=0.6, open_time=0.2, wide=0.6)
    for bar in (8, 10, 48):
        melody(high, voice, riff, bar, **settings)
    melody(high, voice, [(at, long, "Eb5" if name == "E5" else name) for at, long, name in riff], 50, **settings)
    melody(high, voice, turn, 12, **settings)
    # Here the last chord is C, not A.
    fast = [(at, long * 0.96, "C5" if name == "C#5" else name) for at, long, name in THEME]
    melody(high, voice, fast, 16, **settings)
    melody(high, voice, [n for n in fast if n[0] < 16] + [(16, 3, "D5"), (19, 1, "F5"), (20, 2, "G5"), (22, 2, "Bb5"), (24, 3.5, "A5"), (28, 2, "G5"), (30, 2, "E5")], 24, **settings)
    melody(high, voice, [(0, 1.9, "D5"), (2, 1.9, "Bb4"), (4, 1.9, "G4"), (6, 1.9, "D5"), (8, 3.8, "Eb5"), (12, 1.9, "G5"), (14, 1.9, "F5"), (16, 5.5, "D5"), (22, 1.9, "F5"), (24, 3.8, "E5"), (28, 3.8, "C#5")], 40, **settings)
    grand = dict(settings, cutoff=2600, attack=0.01, glide=0.03)
    melody(high, voice, [(at * 2, long * 1.95, name) for at, long, name in THEME], 56, **grand)
    melody(high, voice, [(at * 2, long * 1.95, name) for at, long, name in THEME], 56, 12, 0.4, **grand)
    high.join(voice, -19.5, wet=0.22, echo=0.22, low=200)
    crowd = high.track()
    for bar in range(56, 72, 2):
        high.put(crowd, s.choir(near(chord(chords[bar])[1], 66), 7.6 * high.beat, rng, "a", 0.12, 0.8), bar)
    for bar in range(32, 40, 2):
        high.put(crowd, s.choir(near(chord(chords[bar])[1], 62), 7.6 * high.beat, rng, "o", 0.6, 0.8), bar)
    high.join(crowd, -27, wet=0.5, duck=0.4, low=220)
    return layers(base, high.finish(2.4, 0.45, duck=0.4), -14.5, CLEAR)


def finale():
    """96 beats a minute, 40 bars. The truth goes out to every screen in the district."""
    song = Song("finale", 96, 40, 12)
    rng = song.rng
    bright = ("Dmadd9", "Bbmaj7", "F", "C", "Gm9", "Bbmaj7", "Ebmaj7", "A7sus4")
    end = ("Bb", "C", "D", "D", "Gm", "A", "D", "Dsus4")
    chords = THEME_CHORDS + bright + THEME_CHORDS + THEME_CHORDS + end

    lone = song.track()
    for at, long, name in THEME:
        song.put(lone, s.keys(key(name), long * song.beat, rng, 0.8, 0.0, 1.6), 0, at)
        song.put(lone, s.bell(key(name) + 12, 3.0, rng, 0.35, 0.2), 0, at, 0.35)
    for bar in range(8):
        for k, m in enumerate(near(chord(chords[bar])[1], 55)):
            song.put(lone, s.keys(m, 3.6 * song.beat, rng, 0.45, (k - 1.5) * 0.2, 1.4), bar, k * 0.03)
    song.join(lone, -25, wet=0.6, echo=0.25, repeat=1.0)

    pads = song.track()
    for bar, name in enumerate(chords):
        grow = 650 + 80 * min(bar, 16) + (700 if bar >= 32 else 0)
        song.put(pads, s.pad(near(chord(name)[1], 59), 4 * song.beat, rng, grow, 1.9, 0.35 if bar >= 8 else 1.2, 2.0, 7, 0.16), bar, 0, 0.6 if bar < 8 else 1)
    song.join(d.chorus(pads, 0.33, 0.003, 0.011, 0.5), -21.5, wet=0.4, duck=0.35, low=130)

    crowd = song.track()
    for bar in range(16, 40):
        song.put(crowd, s.choir(near(chord(chords[bar])[1], 66), 4 * song.beat, rng, "a" if bar >= 24 else "o", 0.35, 1.4), bar)
    song.join(crowd, -25, wet=0.65, low=220)

    low = song.track()
    for bar in range(8, 40):
        root = chord(chords[bar])[0] + (12 if chord(chords[bar])[0] < 28 else 0)
        for k in range(8 if bar < 32 else 16):
            each = 0.5 if bar < 32 else 0.25
            song.put(low, s.bass(root + (12 if k % 8 in (3, 6) else 0), each * 0.84 * song.beat, rng, 230 + 16 * bar, 3.6, 0.12, 0.2, 1.7, 0.75, accent=1.0 if k % 4 == 0 else 0.6), bar, k * each, 1 if k % 4 == 0 else 0.75)
    song.join(low, -19.5, duck=0.45, back=0.12)

    notes = song.track()
    glass = lambda m, long, k: s.pluck(m, long, rng, 1250, 4.5, 0.1, 0.3, "saw", 0.65 * (-1) ** k)
    arpeggio(song, notes, chords[8:], (0, 2, 4, 1, 3, 5, 2, 4), glass, start=8, step=0.25, long=0.2, octave=12)
    song.join(notes, -27, wet=0.3, echo=0.4, duck=0.3, low=260)

    drums = song.track()
    big, room = s.kick(0.95, 45, 0.42), s.snare(0.32, 1.0, 172)
    for bar in range(12, 16):
        song.kick(drums, big, bar, 0, 0.7)
        song.kick(drums, big, bar, 2, 0.5)
    for bar in range(16, 40):
        for at, level in ((0, 1), (1.5 if bar % 2 else 2.5, 0.8)) + (((3.5, 0.6),) if bar % 4 == 3 else ()):
            song.kick(drums, big, bar, at, level)
        song.put(drums, room, bar, 1, 0.66)
        song.put(drums, room, bar, 3, 0.66)
        if bar % 8 == 7:
            for k, hz in enumerate((165, 165, 139, 124, 110, 98, 82, 82)):
                song.put(drums, s.tom(hz, -0.7 + 0.2 * k), bar, 2 + k * 0.25, 0.8)
    for k in range(12):
        song.put(drums, room, 15, 1 + k * 0.25, 0.1 + 0.03 * k)
    song.join(drums, -18.5, wet=0.14)
    tops = song.track()
    for bar in range(16, 40):
        for k in range(8):
            song.put(tops, s.hat(0.05 if k % 2 == 0 else 0.16, k % 3), bar, k / 2, 0.6 if k % 2 else 0.4)
    for bar in (8, 16, 24, 32, 34):
        song.put(tops, s.cymbal(3.4), bar, 0, 0.9)
    song.join(tops, -26.5, wet=0.15)
    moves = song.track()
    for bar, bars in ((6, 2), (14, 2), (30, 2)):
        song.put(moves, s.riser(bars * 4 * song.beat, rng, 250, 9000, "D3"), bar, 0, 0.6)
    for bar in (8, 16, 32, 34):
        song.put(moves, s.impact(rng, 5.0, 36.7), bar)
    song.join(moves, -25, wet=0.25)

    voice = song.track()
    brass = dict(cutoff=1700, sweep=2.3, attack=0.05, glide=0.035, vibrato=0.22, spread=0.13, release=0.7, voices=5, octave=0.6, open_time=0.6)
    melody(song, voice, [(0, 4, "D4"), (4, 4, "F4"), (8, 4, "A4"), (12, 4, "G4"), (16, 4, "Bb4"), (20, 4, "D5"), (24, 4, "G4"), (28, 4, "A4")], 8, gain=0.7, **brass)
    melody(song, voice, THEME, 16, **brass)
    melody(song, voice, THEME, 24, **brass)
    melody(song, voice, THEME, 24, 12, 0.5, **brass)
    melody(song, voice, [(0, 3, "D5"), (3, 1, "F5"), (4, 3, "E5"), (7, 1, "G5"), (8, 6, "F#5"), (14, 2, "A5"), (16, 3, "Bb5"), (19, 1, "A5"), (20, 2, "G5"), (22, 2, "E5"), (24, 7, "D5")], 32, **brass)
    song.join(voice, -18.5, wet=0.38, echo=0.2, low=150)
    return master(song.finish(4.4, 0.45), -15.5, CLEAR)


def credits():
    """104 beats a minute, 48 bars. The rain stops, the road leads out of the city, the theme in F major."""
    song = Song("credits", 104, 48, 10)
    rng = song.rng
    road = ("Bb", "C", "Dm", "F/A", "Bb", "C", "F", "C/E")
    bridge = ("Dm7", "Dm7", "Bbmaj7", "Bbmaj7", "Gm7", "Gm7", "C7sus4", "C")
    chords = road + road + HOME_CHORDS + HOME_CHORDS + bridge + HOME_CHORDS

    pads = song.track()
    for bar, name in enumerate(chords):
        song.put(pads, s.pad(near(chord(name)[1], 60), 4 * song.beat, rng, 1300 if bar >= 8 else 700 + 75 * bar, 1.7, 0.25, 1.3, 7, 0.15), bar)
    song.join(d.chorus(pads, 0.45, 0.003, 0.01, 0.55), -22, wet=0.35, duck=0.45, low=150)

    low = song.track()
    for bar in range(4, 48):
        root = chord(chords[bar])[0] + (12 if chord(chords[bar])[0] < 28 else 0)
        if 32 <= bar < 36:
            song.put(low, s.bass(root, 3.7 * song.beat, rng, 220, 1.4, 0.7, 0.1, 1.2, 0.9, "warm", release=0.2), bar)
            continue
        for k in range(8):
            song.put(low, s.bass(root + (12 if k % 2 else 0), 0.4 * song.beat, rng, 420, 3.4, 0.1, 0.18, 1.6, 0.7, accent=1 if k % 2 == 0 else 0.7), bar, k / 2, 1 if k % 2 == 0 else 0.8)
    song.join(low, -20, duck=0.35, back=0.12)

    drums, tops = song.track(), song.track()
    tight, room = s.kick(0.8, 48, 0.3), s.snare(0.26, 0.9, 184)
    for bar in range(8, 48):
        if 32 <= bar < 40:
            if bar >= 36:
                for beat in range(4):
                    song.kick(drums, tight, bar, beat, 0.8)
            continue
        for at in (0, 2) + ((2.5,) if bar % 2 else ()):
            song.kick(drums, tight, bar, at)
        for beat in (1, 3):
            song.put(drums, room, bar, beat, 0.62)
        for k in range(16):
            song.put(tops, s.hat(0.035 if k % 4 != 2 else 0.14, k % 4), bar, k / 4, (0.6 if k % 4 == 2 else 0.28) * rng.uniform(0.8, 1))
        if bar % 8 == 7:
            for k, hz in enumerate((165, 139, 139, 110, 110, 82)):
                song.put(drums, s.tom(hz, -0.6 + 0.24 * k), bar, 2.5 + k * 0.25, 0.75)
    for k in range(8):
        song.put(drums, room, 39, k * 0.5, 0.15 + 0.06 * k)
    for bar in (8, 16, 24, 40):
        song.put(tops, s.cymbal(2.8), bar, 0, 0.9)
    song.join(drums, -19, wet=0.12)
    song.join(tops, -26.5, wet=0.1)

    notes = song.track()
    glass = lambda m, long, k: s.pluck(m, long, rng, 1500, 4.0, 0.09, 0.28, "saw", 0.6 * (-1) ** k)
    arpeggio(song, notes, chords, (0, 1, 2, 3, 4, 3, 2, 1, 0, 2, 1, 3, 2, 4, 3, 5), glass, step=0.25, long=0.2, octave=12, loud=(1, 0.65, 0.8, 0.65))
    song.join(notes, -27, wet=0.3, echo=0.4, duck=0.3, low=260)

    far = song.track()
    for bar in range(32, 40):
        for k, m in enumerate(near(chord(chords[bar])[1], 72)):
            song.put(far, s.bell(m, 2.6, rng, 0.5, (k - 1.5) * 0.4), bar, k * 0.75)
    song.join(far, -29, wet=0.6, echo=0.4)

    moves = song.track()
    for bar, bars in ((6, 2), (14, 2), (38, 2)):
        song.put(moves, s.riser(bars * 4 * song.beat, rng, 300, 9000), bar, 0, 0.5)
    for bar in (8, 16, 40):
        song.put(moves, s.impact(rng, 4.0, 43.65), bar, 0, 0.8)
    song.join(moves, -29, wet=0.2)

    voice = song.track()
    warm = dict(cutoff=1900, sweep=2.0, attack=0.025, glide=0.03, vibrato=0.2, spread=0.11, release=0.6, voices=5, octave=0.35, open_time=0.5)
    melody(song, voice, [(0, 1.5, "D5"), (1.5, 0.5, "F5"), (2, 2, "D5"), (4, 1.5, "E5"), (5.5, 0.5, "G5"), (6, 2, "E5"), (8, 3, "F5"), (11, 1, "E5"), (12, 4, "C5"),
                         (16, 1.5, "D5"), (17.5, 0.5, "F5"), (18, 2, "Bb5"), (20, 2, "G5"), (22, 2, "E5"), (24, 4, "F5"), (28, 3, "G5")], 8, gain=0.85, **warm)
    for bar in (16, 24, 40):
        melody(song, voice, HOME, bar, **warm)
    for bar in (24, 40):
        melody(song, voice, HOME, bar, -12, 0.5, **warm)
    song.join(voice, -19, wet=0.35, echo=0.25, low=160)
    return master(song.finish(3.2, 0.45), -16, CLEAR)


_done = {}


def layered(make, which):
    """Both layers come out of the same calculation."""
    if make not in _done:
        _done[make] = make()
    return _done[make][which]


SOUNDS = {"MusicMenu": menu, "MusicCalm": calm, "MusicTension": lambda: layered(tension, 0), "MusicTensionHigh": lambda: layered(tension, 1),
          "MusicChase": lambda: layered(chase, 0), "MusicChaseHigh": lambda: layered(chase, 1), "MusicFinale": finale, "MusicCredits": credits}
LOOPS = set(SOUNDS)
USES = ("synth",)
