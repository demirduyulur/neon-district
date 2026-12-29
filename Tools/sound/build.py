"""Makes every sound and every piece of music of the game, without a recording or a sample library.

  $A/tools/venv/bin/python Tools/sound/build.py            everything that is missing or older than its code
  $A/tools/venv/bin/python Tools/sound/build.py Rain Horn  only these (all variants)
  $A/tools/venv/bin/python Tools/sound/check.py            measures all files and draws pictures of them
  Tools/unreal/sound.py                                    imports them into /Game/Audio, run it inside the Unreal editor

The files go to $A/build/sound, with sounds.json as a list for the import. ($A is ~/UnrealProjects/neon-assets)
"""
import json
import math
import re
import sys
import time
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True
import dsp

HERE = Path(__file__).resolve().parent
MODULES = [name for name in ("ambience", "cars", "effects", "songs") if (HERE / f"{name}.py").exists()]


def make(module, name):
    start = time.time()
    source = __import__(module)
    x = source.SOUNDS[name]()
    dsp.save(name, x)
    facts = {"loop": name in source.LOOPS, "seconds": len(x) / dsp.SR, "lufs": round(float(dsp.lufs(x)), 2)}
    print(f"{name:14s} {facts['seconds']:6.1f} s  {'mono  ' if x.ndim == 1 else 'stereo'} {facts['lufs']:6.1f} LUFS  peak {20 * math.log10(abs(x).max()):5.1f} dB  made in {time.time() - start:.1f} s", flush=True)
    return name, facts


def main(wanted):
    catalog = dsp.HOME / "sounds.json"
    old = json.loads(catalog.read_text()) if catalog.exists() else {}
    jobs, names = [], []
    for module in MODULES:
        source = __import__(module)
        code = max((HERE / f"{m}.py").stat().st_mtime for m in {module, "dsp"} | set(getattr(source, "USES", ())))
        for name in source.SOUNDS:
            names.append(name)
            file = dsp.HOME / f"{name}.wav"
            if name in wanted or re.sub(r"\d+$", "", name) in wanted or module in wanted or name not in old or (not wanted and (not file.exists() or file.stat().st_mtime < code)):
                jobs.append((module, name))
    # Three at a time: a piece of music needs up to 1.5 GB.
    with ProcessPoolExecutor(3) as pool:
        for name, facts in pool.map(make, *zip(*jobs)) if jobs else ():
            old[name] = facts
    # A piece with two layers has one loudness, that of both together.
    for name in names:
        if name + "High" in names:
            old[name]["lufs"] = old[name + "High"]["lufs"] = round(float(dsp.lufs(dsp.load(dsp.HOME / f"{name}.wav") + dsp.load(dsp.HOME / f"{name}High.wav"))), 2)
    catalog.write_text(json.dumps({name: old[name] for name in names}, indent=1))
    print(len(jobs), "made,", len(names), "in the list")


if __name__ == "__main__":
    main(set(sys.argv[1:]))
