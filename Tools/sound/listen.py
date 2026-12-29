"""Records what the player would hear, without a single sound from the speakers, and draws it.

  $S/bin/ue_python Tools/unreal/sound.py LOG with NEON_SOUND_LAB=1     makes the empty test map once
  $A/tools/venv/bin/python Tools/sound/listen.py SCENE...              all scenes are listed below

The game runs with a sound device that only computes (-DeterministicAudio). Source/NeonDistrict/NeonAudioTest.cpp plays the steps.
The recording and its picture land in $A/build/sound/check.
"""
import os
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

import dsp
from check import OUT, picture

GAME = Path(__file__).resolve().parents[2] / "NeonDistrict.uproject"
UNREAL = Path(os.environ.get("UNREAL", "/Users/Shared/Epic Games/UE_5.8")) / "Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor"
MENU, CALM, TENSION, CHASE, FINALE, CREDITS = range(1, 7)
SPORT, TAXI, VAN = range(3)

SCENES = {
    # Proves that the speakers stay silent, before anything else runs
    "nothing": """0 volume 0 0 0
        3 end""",
    # One thing after the other, at normal volume
    "single": """0 volume 0.8 0.7 0.85
        1 ambience 1 0 0 0
        7 ambience 0 1 0 0
        13 ambience 1 0 1 0
        19 ambience 0 0 0 0
        22 play Accept
        23 play Move
        24 play Message
        26 at Step 100 0 -150
        26.5 at Step 100 0 -150
        27 at Step 100 0 -150
        28 at Horn1 800 600 0
        30 at CrashHeavy 1200 -600 0
        34 at Fuse 80 0 0
        35 play PowerDown
        42 play MissionDone
        51 end""",
    # Music changes on the beat, the second layer of the chase comes and goes
    "music": """0 volume 0.8 0.7 0.85
        0.5 music 2 0
        14 music 3 0
        24 music 3 1
        34 music 4 0.1
        44 music 4 1
        56 music 4 0
        66 music 2 0
        80 music 0 0
        86 end""",
    # A drive: start, three gears, off the throttle, a slide, then a siren passes
    "drive": """0 volume 0.8 0.7 0.85
        0.5 car 0 1 0 0 0 0 0 0
        3 drive 0 2.6 0.9 1 55 0
        5.6 gear 0
        5.65 drive 0 0.15 0.45 0.2 55 0
        5.8 drive 0 3 0.92 1 95 0
        8.8 gear 0
        8.85 drive 0 0.15 0.5 0.2 95 0
        9 drive 0 4 0.95 1 140 0
        13 drive 0 0.1 0.9 0 140 0
        13.1 drive 0 3 0.35 0 70 0
        16.5 drive 0 0.3 0.4 0.3 60 1
        18.5 drive 0 0.5 0.2 0 20 0
        20 drive 0 1 0 0 0 0
        22 off 0
        24 siren 0 0 -9000 600 0 2200 0 0
        24.5 car 1 0 -5000 400 0 1400 0 0
        24.6 cruise 1 0.1 0 0.4 50 0
        25 car 2 0 5000 -400 0 -1200 0 0
        25.1 cruise 2 0.1 0 0.4 43 0
        33 end""",
    # The whole city at once: is everything still clear, and does nothing distort?
    "full": """0 volume 0.8 0.7 0.85
        0.5 ambience 1 0.7 0 0
        0.5 music 2 0
        1 spot Arcade 900 -500 0
        1 spot Hum -600 300 0
        12 music 4 0
        14 car 0 1 0 0 0 0 0 0
        14 ambience 1 0.1 1 0
        14.5 drive 0 4 0.9 1 80 0
        19 gear 0
        19.1 drive 0 0.2 0.5 0.2 80 0
        19.4 drive 0 5 0.95 1 150 0.3
        20 music 4 1
        21 siren 0 0 -7000 300 0 1500 0 0
        21 siren 0 0 -8000 -300 0 1650 0 0
        22 car 1 0 6000 400 0 -2500 0 0
        22.1 cruise 1 0.1 0 0.6 70 0
        23 car 2 0 9000 -400 0 -2500 0 0
        23.1 cruise 2 0.1 0 0.6 70 0
        24.5 horn 1
        25 at CrashHeavy 300 0 0
        26 at Glass 300 100 0
        29 power 0
        36 power 1
        44 end""",
}


def record(name):
    OUT.mkdir(parents=True, exist_ok=True)
    steps, result, log = OUT / f"{name}.txt", OUT / f"listen_{name}.wav", OUT / f"{name}.log"
    steps.write_text("\n".join(line.strip() for line in SCENES[name].splitlines()) + "\n")
    result.unlink(missing_ok=True)
    # Both ways to choose the silent device, so that one alone would do. It computes a thirtieth of a second in every frame.
    command = [UNREAL, GAME, "/Game/Lab/sound/L_Sound", "-game", "-nullrhi", "-windowed", "-ResX=640", "-ResY=360", "-unattended", "-nocrashreports", "-nosplash", "-ddc=InstalledNoZenLocalFallback",
               "-DeterministicAudio", "-ini:Engine:[Audio]:AudioMixerModuleName=NonRealtimeAudioRenderer", f"-ExecCmds=t.MaxFPS 30, Neon.SoundTest {steps} {result}", f"-abslog={log}"]
    share = os.environ.get("NEON_SHARE", "").split()
    subprocess.run([*share, *map(str, command)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=560)
    lines = [line.split("]", 2)[-1] for line in log.read_text(errors="replace").splitlines() if any(word in line for word in ("NEON", "LogNeonAudio", "Fatal", "Ensure", "Assertion", "LogAudio", "Using Audio"))]
    print("\n".join(dict.fromkeys(line[:200] for line in lines)))
    return result


def draw(name, file):
    x = dsp.load(file)
    size = dsp.seconds(0.4)
    each = np.array([dsp.lufs(x[i:i + size], False) for i in range(0, len(x) - size, size // 4)])
    figure, axes = plt.subplots(2, 1, figsize=(18, 10), height_ratios=(3, 1))
    picture(axes[0], x, f"{name}: {dsp.lufs(x):.1f} LUFS, peak {20 * np.log10(np.abs(x).max() + 1e-9):.1f} dB")
    axes[1].plot(np.arange(len(each)) * size / 4 / dsp.SR + 0.2, each, color="#3a6ea5", linewidth=1)
    axes[1].set(xlim=(0, len(x) / dsp.SR), ylim=(-60, 0), ylabel="LUFS in 0.4 s")
    axes[1].grid(alpha=0.3)
    for line in SCENES[name].splitlines():
        at, what = line.strip().split(" ", 1)
        axes[1].text(float(at), -58 + 5 * (int(float(at) * 2) % 10), what[:22], fontsize=6)
    figure.subplots_adjust(0.04, 0.04, 0.99, 0.97, hspace=0.45)
    figure.savefig(OUT / f"listen_{name}.png", dpi=75)
    plt.close(figure)
    print(f"{name}: {len(x) / dsp.SR:.1f} s, {dsp.lufs(x):.1f} LUFS, peak {20 * np.log10(np.abs(x).max() + 1e-9):.1f} dB, {np.sum(np.abs(x) >= 0.999)} samples at the limit, picture {OUT / f'listen_{name}.png'}")


for scene in sys.argv[1:] or [name for name in SCENES if name != "nothing"]:
    recording = record(scene)
    if recording.exists():
        draw(scene, recording)
    else:
        print(f"{scene}: no recording")
