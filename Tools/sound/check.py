"""Measures every file in $A/build/sound and draws it, because whoever writes this code can't listen to it.

  $A/tools/venv/bin/python Tools/sound/check.py [names]     numbers for all files, pictures in $A/build/sound/check

Loudness in LUFS, highest peak between the samples, offset from zero, the middle of the spectrum, and for loops the seam:
how the jump from the last to the first sample and the sudden energy there compare with the rest of the sound. Above 1 it may click.
"""
import json
import re
import sys

sys.dont_write_bytecode = True
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
from scipy import signal

import dsp

OUT = dsp.HOME / "check"


def seam(x):
    """1 is as sudden as the most sudden moment inside the sound."""
    x = x[:, None] if x.ndim == 1 else x
    around = np.vstack((x[-24000:], x[:24000]))
    jump = np.abs(x[0] - x[-1]).max() / (np.abs(np.diff(x[:], axis=0)).max() + 1e-9)
    # Energy above 3 kHz in windows of 2 ms, against the loudest window of the whole sound
    def bursts(y):
        high = signal.sosfiltfilt(signal.butter(4, 3000, "high", fs=dsp.SR, output="sos"), y, axis=0) ** 2
        return high.sum(1)[:len(y) // 96 * 96].reshape(-1, 96).mean(1)
    inside, there = bursts(x), bursts(around)
    return jump, there[245:256].max() / (inside.max() + 1e-15)


def measure(x):
    flat = dsp.mono(x)
    f, power = signal.welch(flat, dsp.SR, nperseg=8192)
    up = signal.resample_poly(x, 4, 1, axis=0)
    return {"seconds": len(x) / dsp.SR, "channels": 1 if x.ndim == 1 else 2, "lufs": dsp.lufs(x), "peak": 20 * np.log10(np.abs(up).max()),
            "offset": float(np.abs(x.mean(0)).max()), "middle": float((f * power).sum() / power.sum())}


def picture(axis, x, title):
    """Spectrogram with a logarithmic frequency axis, 30 Hz to 20 kHz, and the waveform below it."""
    flat = dsp.mono(x)
    size = 4096 if len(flat) > 3 * dsp.SR else 1024
    hop = max(len(flat) // 900, 32)
    flat = np.concatenate((flat, np.zeros(max(0, size * 2 - len(flat)))))
    f, t, s = signal.stft(flat, dsp.SR, nperseg=size, noverlap=size - hop, nfft=8192, boundary="zeros")
    rows = np.geomspace(30, 20000, 260)
    level = 20 * np.log10(np.abs(s) + 1e-9)
    image = np.stack([np.interp(rows, f, level[:, k]) for k in range(level.shape[1])], 1)
    # High notes carry less energy, so every octave is drawn 3 dB brighter.
    image += 3 * np.log2(rows / 1000)[:, None]
    top = np.percentile(image, 99.8)
    axis.imshow(image, origin="lower", aspect="auto", extent=(0, t[-1], 0, 1), vmin=top - 70, vmax=top, cmap="magma")
    marks = (50, 100, 200, 500, 1000, 2000, 5000, 10000)
    axis.set_yticks([np.log(m / 30) / np.log(20000 / 30) for m in marks], [f"{m // 1000}k" if m >= 1000 else m for m in marks], fontsize=6)
    axis.tick_params(axis="x", labelsize=6)
    axis.set_title(title, fontsize=8)
    n = len(dsp.mono(x))
    step = max(n // 900, 1)
    y = dsp.mono(x)[:n // step * step].reshape(-1, step)
    below = axis.inset_axes([0, -0.42, 1, 0.26])
    below.fill_between(np.arange(len(y)), y.min(1), y.max(1), color="#3a6ea5", linewidth=0)
    below.set_ylim(-1, 1)
    below.set_xlim(0, len(y))
    below.axis("off")


def main(names):
    listed = json.loads((dsp.HOME / "sounds.json").read_text())
    OUT.mkdir(exist_ok=True)
    chosen = [n for n in listed if (dsp.HOME / f"{n}.wav").exists() and (not names or n in names or re.sub(r"\d+$", "", n) in names)]
    wrong, total = [], 0
    for start in range(0, len(chosen), 9):
        some = chosen[start:start + 9]
        figure, axes = plt.subplots(3, 3, figsize=(17, 13))
        for axis in axes.flat[len(some):]:
            axis.axis("off")
        for axis, name in zip(axes.flat, some):
            x = dsp.load(dsp.HOME / f"{name}.wav")
            m = measure(x)
            total += m["seconds"] * m["channels"]
            line = f"{name:14s} {m['seconds']:6.1f} s {m['channels']}ch {m['lufs']:6.1f} LUFS  peak {m['peak']:5.1f} dB  offset {m['offset']:.4f}  middle {m['middle']:5.0f} Hz"
            if listed[name]["loop"]:
                jump, burst = seam(x)
                line += f"  seam {jump:.2f} {burst:.2f}"
                if jump > 1 or burst > 1.01:
                    wrong.append(f"{name}: the loop may click")
            if m["peak"] > -0.99:
                wrong.append(f"{name}: peak {m['peak']:.2f} dB")
            if m["offset"] > 0.003:
                wrong.append(f"{name}: not centered")
            print(line)
            picture(axis, x, f"{name}  {m['lufs']:.1f} LUFS  {m['peak']:.1f} dB")
        figure.subplots_adjust(0.03, 0.09, 0.99, 0.97, 0.09, 0.62)
        file = OUT / f"sheet{start // 9 + 1}.png"
        figure.savefig(file, dpi=80)
        plt.close(figure)
        print("picture:", file)
    print(f"{len(chosen)} files, {total * dsp.SR * 2 / 1e6:.0f} MB")
    print("\n".join(["PROBLEMS"] + wrong) if wrong else "no problems")


if __name__ == "__main__":
    main(set(sys.argv[1:]))
