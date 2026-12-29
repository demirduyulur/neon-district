"""Imports the ground and the bridges from Tools/city/streets.py as /Game/City/Ground/SM_*.

Run inside Unreal: UnrealEditor-Cmd NeonDistrict.uproject -run=pythonscript -script=Tools/unreal/streets.py   (about 4 minutes)
At the end the new placement file takes effect, so that make_district.py never sees one with meshes that aren't there.
NEON_TILES="SM_Ground_07_07 SM_Ground_08_07" imports only these. NEON_MAP=1 also builds the test map /Game/Lab/streets/L_Streets.
Materials come from /Game/Materials. Until one exists, its place is taken by a plain one in /Game/Lab/streets.
"""
import glob
import json
import os
import sys
import time

import unreal

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import look
import neon

BUILD = os.path.expanduser("~/UnrealProjects/neon-assets/build/streets")
# color, roughness, metal
PLAIN = {"M_Asphalt": ((0.022, 0.023, 0.026), 0.28, 0), "M_Sidewalk": ((0.12, 0.118, 0.115), 0.45, 0), "M_Curb": ((0.2, 0.2, 0.195), 0.5, 0), "M_Paint": ((0.62, 0.62, 0.6), 0.35, 0),
         "M_Tactile": ((0.55, 0.36, 0.03), 0.5, 0), "M_Lot": ((0.05, 0.05, 0.052), 0.6, 0), "M_Metal": ((0.12, 0.115, 0.11), 0.35, 1), "M_Concrete": ((0.16, 0.158, 0.15), 0.6, 0),
         "M_PaintedMetal": ((0.4, 0.4, 0.4), 0.4, 0), "M_PropGlow": ((0.8, 0.8, 0.8), 0.4, 0)}


def find_materials():
    """{slot: path}, with a plain stand-in for each material that doesn't exist yet"""
    found = {}
    for slot, (color, rough, metal) in PLAIN.items():
        path = f"/Game/Materials/{slot}"
        if not neon.assets.does_asset_exist(path):
            path = f"/Game/Lab/streets/{slot}"
            if not neon.assets.does_asset_exist(path):
                g = neon.Graph(path)
                base = g.node("Constant3Vector", constant=unreal.LinearColor(*color))
                tint = g.node("VertexColor")
                g.set(BASE_COLOR=g.node("Multiply", {"A": base, "B": tint}), ROUGHNESS=rough, METALLIC=metal)
                g.save()
        found[slot] = path
    return found


def main():
    start = time.time()
    materials = find_materials()
    wanted = os.environ.get("NEON_TILES", "").split()
    files = [f"{BUILD}/{n}.glb" for n in wanted] or sorted(glob.glob(f"{BUILD}/SM_*.glb"))
    for file in files:
        name = os.path.basename(file)[:-4]
        neon.import_mesh(file, f"/Game/City/Ground/{name}", materials, collision="exact")
    print("imported", len(files), "meshes in %.0f s," % (time.time() - start), "plain materials:", [s for s, p in materials.items() if "/Lab/" in p])
    if os.path.exists(f"{BUILD}/place_next.json"):
        with open(f"{BUILD}/place_next.json") as f:
            meshes = [m["mesh"] for m in json.load(f)["meshes"]]
        missing = [m for m in meshes if not neon.assets.does_asset_exist(m)]
        if missing:
            print("not in Unreal yet, so place.json stays as it was:", missing[:5])
        else:
            os.replace(f"{BUILD}/place_next.json", f"{BUILD}/place.json")
            print("place.json has", len(meshes), "meshes")
    if os.environ.get("NEON_MAP"):
        world = neon.new_map("/Game/Lab/streets/L_Streets")
        with open(f"{BUILD}/place.json") as f:
            plan = json.load(f)
        plan["meshes"] = [m for m in plan["meshes"] if neon.assets.does_asset_exist(m["mesh"])]
        with open(f"{BUILD}/place_test.json", "w") as f:
            json.dump(plan, f)
        print("placed", neon.place(world, f"{BUILD}/place_test.json"))
        look.add_night(world, (0, 0, 200))
        # A bright, high light, because the ground alone has no lamps
        sun = neon.spawn(unreal.DirectionalLight, (0, 0, 30000), (-42, 30, 0), "TestLight").light_component
        sun.set_mobility(unreal.ComponentMobility.MOVABLE)
        sun.set_intensity(3.0)
        neon.save_map(world, "/Game/Lab/streets/L_Streets")


main()
