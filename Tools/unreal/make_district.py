"""Builds /Game/Maps/District, the map of the game, from the placement files of all packages.

Run it in the editor after a generator in Tools/city or an import script in Tools/unreal has changed something.
Placement files: ~/UnrealProjects/neon-assets/build/<package>/place.json. The format is described in neon.place.
"""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import unreal

import look
import neon

MAP = "/Game/Maps/District"
BUILD = os.path.expanduser("~/UnrealProjects/neon-assets/build")
PACKAGES = ("streets", "buildings", "shops", "signs", "props")


def usable(path):
    """The placement file, or a copy without the meshes that aren't in the project yet. None if there is no file or if most are missing."""
    if not os.path.exists(path):
        return None
    with open(path) as f:
        plan = json.load(f)
    meshes = {item["mesh"] for item in plan.get("meshes", [])}
    missing = {m for m in meshes if not neon.assets.does_asset_exist(m)}
    if not missing:
        return path
    print(f"DISTRICT {len(missing)} of {len(meshes)} meshes of {path} aren't imported, for example {min(missing)}")
    if len(missing) > len(meshes) / 2:
        return None
    plan["meshes"] = [item for item in plan["meshes"] if item["mesh"] not in missing]
    with open(f"{path}.part", "w") as f:
        json.dump(plan, f)
    return f"{path}.part"


world = neon.new_map(MAP)
look.add_night(world, (-3000, 900, 400), 0)
gray = False
for package in PACKAGES:
    path = f"{BUILD}/{package}/place.json"
    spare = f"{BUILD}/grey/{package}.json"  # simple gray shapes, as long as a package isn't finished
    ready = usable(path)
    if ready:
        print(f"DISTRICT {package}: {neon.place(world, ready)} things")
    elif os.path.exists(spare):
        print(f"DISTRICT {package}: {neon.place(world, spare)} gray shapes")
        gray = True
    else:
        print(f"DISTRICT {package}: missing")
if gray:
    # The gray shapes don't glow, so without this it would be pitch dark.
    sun = neon.spawn(unreal.DirectionalLight, (0, 0, 30000), (-60, 120, 0), "TestLight").light_component
    sun.set_mobility(unreal.ComponentMobility.MOVABLE)
    sun.set_intensity(3)
neon.save_map(world, MAP)
print("DISTRICT_DONE")
