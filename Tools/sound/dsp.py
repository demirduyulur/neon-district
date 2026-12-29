"""Building blocks for sounds: oscillators, noise, filters, rooms, dynamics, loudness and WAV files.

Mono is an array (n,), stereo is (n, 2), always 48 kHz. Everything that has to loop is built in a circle: noise from a random
spectrum, events that wrap around the end, filters and rooms as a product of spectra. So a loop has no seam that could click.
"""
import os
import wave
from pathlib import Path

HOME = Path(os.environ.get("NEON_ASSETS", Path.home() / "UnrealProjects/neon-assets")) / "build/sound"
os.environ.setdefault("NUMBA_CACHE_DIR", str(HOME / "cache"))

import numpy as np
from numba import njit
from scipy import signal
from scipy.fft import irfft, next_fast_len, rfft, rfftfreq

SR = 48000


def dice(*name):
    """Random numbers that are the same on every run."""
    return np.random.default_rng([ord(c) for c in "/".join(map(str, name))])


def db(x):
    return 10 ** (np.asarray(x, "f8") / 20)


def seconds(t):
    return int(round(t * SR))


def times(n):
    return np.arange(n) / SR


def note(name):
    """'A4' -> 440 Hz. Also accepts MIDI numbers."""
    if not isinstance(name, str):
        return 440 * 2 ** ((name - 69) / 12)
    step = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}[name[0]] + name.count("#") - name[1:].count("b")
    return 440 * 2 ** ((step + 12 * (int(name[-1]) + 1) - 69) / 12)


# ---- Oscillators ----

def _tables(harmonics, size=4096):
    """One waveform as a table for each octave, with only the harmonics that fit below 20 kHz."""
    result = []
    for octave in range(11):
        top = 27.5 * 2 ** (octave + 1)
        spectrum = np.zeros(size // 2 + 1, complex)
        count = min(len(harmonics), max(1, int(20000 / top)))
        spectrum[1:count + 1] = harmonics[:count]
        result.append(np.fft.irfft(spectrum * size / 2))
    result = np.array(result)
    return np.hstack((result, result[:, :1]))


_k = np.arange(1, 800)
WAVES = {
    "saw": _tables(-1j * 2 / np.pi / _k * (-1.0) ** _k),
    "square": _tables(np.where(_k % 2, -1j * 4 / np.pi / _k, 0)),
    "triangle": _tables(np.where(_k % 2, -1j * 8 / np.pi ** 2 / _k ** 2 * (-1.0) ** ((_k - 1) // 2), 0)),
    "sine": _tables(np.array([-1j])),
    "quarter": _tables(-1j * 2 / np.pi / _k * np.sin(np.pi * _k * 0.25) * 2),
    "thin": _tables(-1j * 2 / np.pi / _k * np.sin(np.pi * _k * 0.125) * 2),
    # Between a triangle and a saw, for soft basses and pads
    "warm": _tables(-1j / _k ** 1.45),
    # A reed organ: strong odd harmonics that fall off quickly
    "organ": _tables(-1j * np.where(_k < 12, 1.0, 0) / _k ** 1.1 * np.where(_k % 2, 1, 0.45)),
}


@njit(cache=True)
def _oscillate(freq, tables, phase):
    size = tables.shape[1] - 1
    out = np.empty(len(freq))
    for i in range(len(freq)):
        f = freq[i]
        level = 0
        while level < tables.shape[0] - 1 and 55.0 * 2.0 ** level < f:
            level += 1
        x = phase * size
        j = int(x)
        out[i] = tables[level, j] + (tables[level, j + 1] - tables[level, j]) * (x - j)
        phase += f / 48000.0
        phase -= np.floor(phase)
    return out


def osc(freq, n=None, kind="saw", phase=0.0):
    """freq: Hz, one number or one for each sample."""
    freq = np.full(n, float(freq)) if np.ndim(freq) == 0 else np.asarray(freq, "f8")
    return _oscillate(freq, WAVES[kind], phase % 1.0)


def fm(freq, n, ratio=1.0, index=1.0, phase=0.0):
    """Two sines, one bends the other. index: one number or an envelope."""
    t = 2 * np.pi * (np.cumsum(freq) / SR if np.ndim(freq) else freq * times(n))
    return np.sin(t + index * np.sin(ratio * t) + phase)


# ---- Noise ----

def curve(points, f):
    """Loudness over frequency from [(Hz, dB), ...], straight lines on a logarithmic scale."""
    x, y = zip(*points)
    return db(np.interp(np.log2(np.maximum(f, 1)), np.log2(x), y))


def noise(n, points, rng, channels=1, together=0.0):
    """Endless noise with a given spectrum: its end fits its start. together: how much both channels share, below 150 Hz all of it."""
    f = rfftfreq(n, 1 / SR)
    gain = curve(points, f)
    gain[f < 15] = 0
    parts = [irfft(gain * np.exp(2j * np.pi * rng.random(len(f))), n) for _ in range(channels + 1)]
    if channels == 1:
        x = parts[0]
        return x / np.std(x)
    shared = np.sqrt(np.clip(together + (1 - together) * np.exp(-((f / 150) ** 2)), 0, 1))
    common = rfft(parts[-1])
    x = np.stack([irfft(rfft(p) * np.sqrt(1 - shared ** 2) + common * shared, n) for p in parts[:-1]], 1)
    return x / np.std(x)


def wander(n, rate, rng, channels=1):
    """A slow, endless random curve with mean 0 and spread 1. rate: about how many times per second it turns."""
    f = rfftfreq(n, 1 / SR)
    gain = np.exp(-((f / rate) ** 2))
    gain[0] = 0
    x = np.stack([irfft(gain * (rng.normal(size=len(f)) + 1j * rng.normal(size=len(f))), n) for _ in range(channels)], 1)
    x = x / (np.std(x, 0) + 1e-30)
    return x[:, 0] if channels == 1 else x


# ---- Filters ----

def shape(x, points):
    """Changes the spectrum in a circle, so a loop stays a loop. points: [(Hz, dB), ...]"""
    n = len(x)
    gain = curve(points, rfftfreq(n, 1 / SR))
    gain[0] = 0
    return irfft(rfft(x, axis=0) * (gain if x.ndim == 1 else gain[:, None]), n, axis=0)


def resonate(x, peaks):
    """Adds resonances in a circle. peaks: [(Hz, dB, Q), ...]"""
    n = len(x)
    f = rfftfreq(n, 1 / SR)
    h = np.ones(len(f), complex)
    for hz, gain, q in peaks:
        s = 1j * f / hz
        h *= (s * s + s * db(gain) / q + 1) / (s * s + s / q + 1)
    return irfft(rfft(x, axis=0) * (h if x.ndim == 1 else h[:, None]), n, axis=0)


def lowpass(x, hz, order=2):
    return signal.sosfilt(signal.butter(order, min(hz, SR * 0.49), "low", fs=SR, output="sos"), x, axis=0)


def highpass(x, hz, order=2):
    return signal.sosfilt(signal.butter(order, hz, "high", fs=SR, output="sos"), x, axis=0)


def bandpass(x, low, high, order=2):
    return signal.sosfilt(signal.butter(order, (low, min(high, SR * 0.49)), "band", fs=SR, output="sos"), x, axis=0)


def bell(x, hz, gain, q=0.8):
    """Raises or lowers one region."""
    a, w = 10 ** (gain / 40), 2 * np.pi * hz / SR
    alpha = np.sin(w) / (2 * q)
    b = np.array([1 + alpha * a, -2 * np.cos(w), 1 - alpha * a])
    c = np.array([1 + alpha / a, -2 * np.cos(w), 1 - alpha / a])
    return signal.lfilter(b / c[0], c / c[0], x, axis=0)


def shelf(x, hz, gain, high=True):
    a, w = 10 ** (gain / 40), 2 * np.pi * hz / SR
    cos, alpha, side = np.cos(w), np.sin(w) / np.sqrt(2), 1 if high else -1
    root = 2 * np.sqrt(a) * alpha
    b = np.array([a * (a + 1 + side * (a - 1) * cos + root), side * -2 * a * (a - 1 + side * (a + 1) * cos), a * (a + 1 + side * (a - 1) * cos - root)])
    c = np.array([a + 1 - side * (a - 1) * cos + root, side * 2 * (a - 1 - side * (a + 1) * cos), a + 1 - side * (a - 1) * cos - root])
    return signal.lfilter(b / c[0], c / c[0], x, axis=0)


@njit(cache=True)
def _svf(x, cutoff, q, mode):
    a = b = 0.0
    out = np.empty(len(x))
    for i in range(len(x)):
        g = np.tan(np.pi * min(max(cutoff[i], 10.0), 23000.0) / 48000.0)
        k = 1.0 / q[i]
        high = (x[i] - (k + g) * a - b) / (1.0 + g * (g + k))
        band = g * high + a
        a = g * high + band
        low = g * band + b
        b = g * band + low
        out[i] = low if mode == 0 else band * k if mode == 1 else high
    return out


def moving(x, cutoff, q=0.7, kind="low"):
    """A filter whose cutoff can change with every sample. kind: low, band or high"""
    n = len(x)
    cutoff, q = (np.broadcast_to(np.asarray(v, "f8"), n).copy() for v in (cutoff, q))
    mode = {"low": 0, "band": 1, "high": 2}[kind]
    if x.ndim == 2:
        return np.stack([_svf(x[:, c].copy(), cutoff, q, mode) for c in range(x.shape[1])], 1)
    return _svf(np.ascontiguousarray(x), cutoff, q, mode)


@njit(cache=True)
def _ladder(x, cutoff, resonance, drive):
    s1 = s2 = s3 = s4 = 0.0
    out = np.empty(len(x))
    for i in range(len(x)):
        total = 0.0
        # Two steps for each sample keep the distortion clean.
        for _ in range(2):
            g = np.tan(np.pi * min(max(cutoff[i], 10.0), 21000.0) / 96000.0)
            g = g / (1.0 + g)
            into = np.tanh(drive * x[i] - 4.0 * resonance[i] * np.tanh(s4))
            v = (into - s1) * g; y = v + s1; s1 = y + v
            v = (y - s2) * g; y = v + s2; s2 = y + v
            v = (y - s3) * g; y = v + s3; s3 = y + v
            v = (y - s4) * g; y = v + s4; s4 = y + v
            total += y
        out[i] = 0.5 * total * (1.0 + 1.6 * resonance[i])
    return out


def ladder(x, cutoff, resonance=0.2, drive=1.0):
    """The low-pass of old analog synthesizers: steep, round, and it sings when resonance comes close to 1."""
    n = len(x)
    cutoff, resonance = (np.broadcast_to(np.asarray(v, "f8"), n).copy() for v in (cutoff, resonance))
    return _ladder(np.ascontiguousarray(x), cutoff, resonance, drive)


# ---- Shapes over time ----

def adsr(n, attack, decay, sustain, release, held=None):
    """Loudness of a played note. Times in seconds. held: when the key goes up."""
    held = n / SR - release if held is None else held
    t = times(n)
    x = np.where(t < attack, 1 - np.exp(-3 * t / max(attack, 1e-4)), 0) / (1 - np.exp(-3))
    down = sustain + (1 - sustain) * np.exp(-3 * (t - attack) / max(decay, 1e-4))
    x = np.where(t < attack, x, down)
    level = np.interp(held, t, x)
    return np.where(t < held, x, level * np.exp(-5 * (t - held) / max(release, 1e-4)))


def fall(n, length, attack=0.0005):
    """Starts at once and dies away. length: seconds until 60 dB less"""
    t = times(n)
    return np.minimum(t / max(attack, 1e-6), 1) * np.exp(-6.91 * t / length)


def ends(x, start=0.002, stop=0.01):
    """Fades the first and last moments so that nothing clicks."""
    x = x.copy()
    a, b = min(seconds(start), len(x) // 2), min(seconds(stop), len(x) // 2)
    ramp = (0.5 - 0.5 * np.cos(np.linspace(0, np.pi, a))) if a else np.zeros(0)
    down = (0.5 + 0.5 * np.cos(np.linspace(0, np.pi, b))) if b else np.zeros(0)
    x[:a] *= ramp if x.ndim == 1 else ramp[:, None]
    x[len(x) - b:] *= down if x.ndim == 1 else down[:, None]
    return x


# ---- Placing ----

def pan(x, side):
    """Mono to stereo. side: -1 left to 1 right, one number or one for each sample"""
    angle = (np.asarray(side) + 1) * np.pi / 4
    return np.stack((x * np.cos(angle), x * np.sin(angle)), 1) * np.sqrt(2)


def mono(x):
    return x if x.ndim == 1 else x.mean(1)


def add(target, x, start, gain=1.0):
    """Mixes x into target. What reaches over the end is cut."""
    start = int(round(start))
    skip = max(-start, 0)
    n = min(len(x), len(target) - start)
    if n > skip:
        target[start + skip:start + n] += x[skip:n] * gain


def wrap(target, x, start, gain=1.0):
    """Mixes x into a loop. What reaches over the end goes on at the start."""
    index = (int(round(start)) + np.arange(len(x))) % len(target)
    np.add.at(target, index, x * gain)


def folded(x, n):
    """Lays everything after n over the start: a loop with its own echo."""
    out = x[:n].copy()
    rest = x[n:]
    while len(rest):
        out[:min(n, len(rest))] += rest[:n]
        rest = rest[n:]
    return out


# ---- Rooms ----

def room(length, rng, delay=0.0, bright=0.5, low=1.0, early=0.0, size=0.03):
    """The answer of a room to a clap, in stereo. length: seconds until 60 dB less. bright: how long high notes last (0 to 1).
    low: the same for bass. early: strength of the first single echoes, which arrive within size seconds."""
    n = seconds(length * 1.1)
    f = rfftfreq(n, 1 / SR)
    t = times(n)[:, None]
    out = np.zeros((n, 2))
    edges = [20, 150, 400, 1000, 2500, 6000, 20000]
    last = [low, 1.0, 0.95, 0.55 + 0.4 * bright, 0.25 + 0.6 * bright, 0.08 + 0.5 * bright]
    for low_edge, high_edge, share in zip(edges, edges[1:], last):
        band = np.exp(-0.5 * (np.log2(np.maximum(f, 1) / np.sqrt(low_edge * high_edge)) / (np.log2(high_edge / low_edge) / 2)) ** 4)
        x = irfft(rfft(rng.normal(size=(n, 2)), axis=0) * band[:, None], n, axis=0)
        out += x * np.exp(-6.91 * t / (length * share))
    # It takes a moment until the echoes are dense.
    out *= (1 - np.exp(-t / 0.012))
    out /= np.sqrt((out ** 2).sum(0)).mean()
    if early:
        taps = np.zeros((n, 2))
        for _ in range(14):
            at = rng.uniform(0.004, size)
            i = min(seconds(at), n - 1)
            taps[i, rng.integers(2)] += rng.choice((-1, 1)) * early * rng.uniform(0.3, 1) / (1 + at / size)
        out += taps
    return np.vstack((np.zeros((seconds(delay), 2)), out))


def reverb(x, impulse):
    """What the room adds to x, in stereo, with its tail."""
    x = x if x.ndim == 2 else np.stack((x, x), 1)
    return signal.oaconvolve(x, impulse, axes=0)


def circle_reverb(x, impulse):
    """The same for a loop."""
    n = len(x)
    x = x if x.ndim == 2 else np.stack((x, x), 1)
    return irfft(rfft(x, axis=0) * rfft(folded(impulse, n) if len(impulse) > n else impulse, n, axis=0), n, axis=0)


# ---- Delay effects ----

@njit(cache=True)
def _vary(x, delay):
    out = np.zeros(len(x))
    for i in range(len(x)):
        at = i - delay[i]
        j = int(np.floor(at))
        if j >= 1 and j + 2 < len(x):
            f = at - j
            a, b, c, d = x[j - 1], x[j], x[j + 1], x[j + 2]
            out[i] = b + 0.5 * f * (c - a + f * (2 * a - 5 * b + 4 * c - d + f * (3 * (b - c) + d - a)))
    return out


def chorus(x, rate=0.5, depth=0.0025, delay=0.009, mix=0.5, voices=2):
    """Several slightly detuned copies, different on both sides: makes pads wide."""
    x = x if x.ndim == 2 else np.stack((x, x), 1)
    t = times(len(x))
    out = x * (1 - mix * 0.5)
    for v in range(voices):
        for c in range(2):
            swing = np.sin(2 * np.pi * (rate * (1 + 0.17 * v) * t + v / voices + 0.25 * c))
            out[:, c] += _vary(x[:, c].copy(), (delay * (1 + 0.4 * v) + depth * (1 + swing)) * SR) * mix / np.sqrt(voices)
    return out


@njit(cache=True)
def _echo(x, time, feedback, damp, cross, out):
    n = len(x)
    low = np.zeros(2)
    for i in range(n):
        for c in range(2):
            other = 1 - c if cross else c
            back = out[i - time, other] if i >= time else 0.0
            source = x[i - time, c] if i >= time else 0.0
            if cross and c == 1:
                source = 0.0
            v = source + back * feedback
            low[c] += damp * (v - low[c])
            out[i, c] = low[c]


def echo(x, time, feedback=0.45, bright=5000, cross=True):
    """Repeats that jump between left and right and get darker. Returns only the echoes. time: seconds"""
    x = np.ascontiguousarray(x if x.ndim == 2 else np.stack((x, x), 1))
    if cross:
        x = np.stack((x.mean(1), x.mean(1)), 1)
    out = np.zeros_like(x)
    _echo(x, seconds(time), feedback, 1 - np.exp(-2 * np.pi * bright / SR), cross, out)
    return out


# ---- Dynamics ----

def drive(x, amount):
    """Warm distortion, calculated at four times the rate so that it doesn't fold back."""
    up = signal.resample_poly(x, 4, 1, axis=0)
    return signal.resample_poly(np.tanh(up * amount) / np.tanh(amount), 1, 4, axis=0)[:len(x)]


@njit(cache=True)
def _follow(level, attack, release):
    out = np.empty(len(level))
    y = level[0]
    for i in range(len(level)):
        k = attack if level[i] > y else release
        y += k * (level[i] - y)
        out[i] = y
    return out


def compress(x, threshold=-18, ratio=3.0, attack=0.01, release=0.15, knee=6.0, key=None):
    """Turns loud moments down. key: listen to this instead of x"""
    k = mono(np.abs(x if key is None else key)) if x.ndim == 1 or key is not None else np.abs(x).max(1)
    level = 20 * np.log10(_follow(k, 1 - np.exp(-1 / (attack * SR)), 1 - np.exp(-1 / (release * SR))) + 1e-7)
    over = level - threshold
    less = np.where(over > knee / 2, over, np.where(over > -knee / 2, (over + knee / 2) ** 2 / (2 * knee), 0)) * (1 / ratio - 1)
    gain = db(less)
    return x * (gain if x.ndim == 1 else gain[:, None])


def limit(x, ceiling=-1.5, look=0.004, release=0.08):
    """Keeps every peak below the ceiling, also between two samples. It turns down before the peak comes, so nothing clips."""
    peak = np.abs(signal.resample_poly(x, 4, 1, axis=0))
    peak = (peak if x.ndim == 1 else peak.max(1))[:len(x) * 4].reshape(-1, 4).max(1)
    need = np.minimum(1, db(ceiling) / np.maximum(peak, 1e-9))
    width = seconds(look)
    held = -signal.convolve(_highest(-need, width), np.hanning(width + 2)[1:-1] / np.hanning(width + 2).sum(), "same")
    gain = 1 - _follow(1 - np.minimum(held, 1), 1.0, 1 - np.exp(-1 / (release * SR)))
    gain = np.minimum(gain, held)
    return x * (gain if x.ndim == 1 else gain[:, None])


@njit(cache=True)
def _highest(x, width):
    """The highest value within width samples on both sides"""
    n = len(x)
    out = np.empty(n)
    queue = np.empty(n, np.int64)
    head = tail = 0
    ahead = 0
    for i in range(n):
        while ahead < n and ahead <= i + width:
            while tail > head and x[queue[tail - 1]] <= x[ahead]:
                tail -= 1
            queue[tail] = ahead
            tail += 1
            ahead += 1
        while queue[head] < i - width:
            head += 1
        out[i] = x[queue[head]]
    return out


# ---- Loudness ----

def lufs(x, gate=True):
    """Loudness as broadcasters measure it (ITU-R BS.1770)."""
    x = x[:, None] if x.ndim == 1 else x
    y = signal.lfilter([1.53512485958697, -2.69169618940638, 1.19839281085285], [1, -1.69065929318241, 0.73248077421585], x, axis=0)
    y = signal.lfilter([1.0, -2.0, 1.0], [1, -1.99004745483398, 0.99007225036621], y, axis=0)
    size, hop = seconds(0.4), seconds(0.1)
    if len(y) < size:
        y = np.vstack((y, np.zeros((size - len(y), y.shape[1]))))
    total = np.vstack((np.zeros((1, y.shape[1])), np.cumsum(y ** 2, 0)))
    starts = np.arange(0, len(y) - size + 1, hop)
    power = ((total[starts + size] - total[starts]) / size).sum(1)
    if gate:
        power = power[power > 10 ** ((-70 + 0.691) / 10)]
        if len(power):
            power = power[power > power.mean() * 0.1]
    return -0.691 + 10 * np.log10(power.mean()) if len(power) else -99.0


def loud(x, target, ceiling=-1.5):
    """Brings x to a loudness in LUFS and tames the peaks that are too high for it."""
    for _ in range(3):
        x = x * db(target - lufs(x))
        if np.abs(x).max() > db(ceiling):
            x = limit(x, ceiling)
    return x


def loud_loop(x, target, ceiling=-1.5):
    """The same for a loop: the limiter hears the end before the start."""
    n, lead = len(x), min(len(x), seconds(2))
    for _ in range(3):
        x = x * db(target - lufs(x))
        if np.abs(x).max() > db(ceiling):
            x = limit(np.concatenate((x[-lead:], x, x[:lead])), ceiling)[lead:lead + n]
    return x


def peak(x, top):
    """For short sounds: sets the highest point, in dB."""
    return x * db(top) / np.abs(x).max()


# ---- Files ----

def save(name, x, folder=HOME):
    """16 bit with a little noise instead of rounding errors."""
    folder.mkdir(parents=True, exist_ok=True)
    if not np.isfinite(x).all():
        raise ValueError(f"{name} has broken samples")
    if np.abs(x).max() >= 1:
        raise ValueError(f"{name} would clip: {np.abs(x).max():.2f}")
    rng = dice("dither", name)
    x = np.asarray(x, "f8") * 32767 + rng.random(x.shape) - rng.random(x.shape)
    with wave.open(str(folder / f"{name}.wav"), "wb") as f:
        f.setnchannels(1 if x.ndim == 1 else 2)
        f.setsampwidth(2)
        f.setframerate(SR)
        f.writeframes(np.clip(np.rint(x), -32768, 32767).astype("<i2").tobytes())


def load(path):
    with wave.open(str(path), "rb") as f:
        x = np.frombuffer(f.readframes(f.getnframes()), "<i2").astype("f8") / 32768
        return x.reshape(-1, 2) if f.getnchannels() == 2 else x
