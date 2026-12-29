"""Turns the Rocketbox people and their animations into .glb files for Unreal, and builds the things they hold.

    $A/tools/venv/bin/python Tools/city/people_meshes.py            everything (about a minute)
    $A/tools/venv/bin/python Tools/city/people_meshes.py things     only umbrellas, phone and bags
Then run Tools/unreal/people.py inside Unreal. $A is ../neon-assets, everything lands in $A/build/people.

The originals come from 3ds Max: one mesh and 81 bones per person, the same bones for everybody. Here all of them get the
same smaller skeleton: a root at the feet, legs that hang on the pelvis (so that the upper body can move on its own) and
a face of five bones. People look along x, like everything else in the game.
"""
import json
import math
import os
import struct
import sys
import zlib

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.normpath(os.path.join(HERE, "../../../neon-assets"))
PEOPLE = os.path.join(ASSETS, "people")
OUT = os.path.join(ASSETS, "build/people")
FPS = 30
TICKS = 46186158000  # per second in FBX

# The bones that stay. Everything else (most of the face, nubs, footprints) moves with its nearest parent that stays.
SIDES = ("L", "R")
FACE = ("MJaw", "LEye", "REye", "LEyeBlinkTop", "REyeBlinkTop")
FINGERS = [f"{side}_Finger{finger}{joint}" for side in SIDES for finger in range(5) for joint in ("", "1", "2")]
PARENTS = {"Root": None, "Pelvis": "Root", "Spine": "Pelvis", "Spine1": "Spine", "Spine2": "Spine1", "Neck": "Spine2", "Head": "Neck"}
PARENTS.update({name: "Head" for name in FACE})
for _side in SIDES:
    PARENTS.update({f"{_side}_Clavicle": "Neck", f"{_side}_UpperArm": f"{_side}_Clavicle", f"{_side}_Forearm": f"{_side}_UpperArm", f"{_side}_Hand": f"{_side}_Forearm"})
    for _finger in range(5):
        PARENTS.update({f"{_side}_Finger{_finger}": f"{_side}_Hand", f"{_side}_Finger{_finger}1": f"{_side}_Finger{_finger}", f"{_side}_Finger{_finger}2": f"{_side}_Finger{_finger}1"})
    PARENTS.update({f"{_side}_Thigh": "Pelvis", f"{_side}_Calf": f"{_side}_Thigh", f"{_side}_Foot": f"{_side}_Calf", f"{_side}_Toe0": f"{_side}_Foot"})
BONES = list(PARENTS)
# FBX: y up, people look along z. glTF for Unreal: y up, people look along x.
TURN = np.array(((0.0, 0, 1), (0, 1, 0), (-1, 0, 0)))


# ---- FBX ----

class Node:
    __slots__ = ("name", "values", "children")

    def __init__(self, name, values, children):
        self.name, self.values, self.children = name, values, children

    def get(self, name):
        return next((c for c in self.children if c.name == name), None)

    def all(self, name):
        return [c for c in self.children if c.name == name]

    def title(self):
        return self.values[1].split("\0")[0]

    def prop(self, name, default):
        table = self.get("Properties70")
        for entry in table.children if table else ():
            if entry.values[0] == name:
                return np.array(entry.values[4:7], "f8")
        return np.array(default, "f8")


def read_fbx(path):
    """A binary FBX file as a tree of nodes."""
    with open(path, "rb") as f:
        data = f.read()
    head = struct.Struct("<QQQB" if struct.unpack_from("<I", data, 23)[0] >= 7500 else "<IIIB")
    single = {b"Y": "<h", b"C": "<?", b"I": "<i", b"F": "<f", b"D": "<d", b"L": "<q"}
    arrays = {b"f": "<f4", b"d": "<f8", b"l": "<i8", b"i": "<i4", b"b": "|u1"}

    def value(at):
        kind = data[at:at + 1]
        at += 1
        if kind in single:
            return struct.unpack_from(single[kind], data, at)[0], at + struct.calcsize(single[kind])
        if kind in arrays:
            count, packed, size = struct.unpack_from("<III", data, at)
            raw = data[at + 12:at + 12 + size]
            return np.frombuffer(zlib.decompress(raw) if packed else raw, arrays[kind], count), at + 12 + size
        size = struct.unpack_from("<I", data, at)[0]
        raw = data[at + 4:at + 4 + size]
        return (raw.decode("utf-8", "replace") if kind == b"S" else raw), at + 4 + size

    def node(at):
        end, count, _, length = head.unpack_from(data, at)
        if not end:
            return None, at + head.size
        at += head.size
        name = data[at:at + length].decode()
        at += length
        values, children = [], []
        for _ in range(count):
            v, at = value(at)
            values.append(v)
        while at < end:
            child, at = node(at)
            if child is None:
                break
            children.append(child)
        return Node(name, values, children), end

    top, at = [], 27
    while True:
        n, at = node(at)
        if n is None:
            return Node("", [], top)
        top.append(n)


def euler(degrees):
    """Rotation matrices for x, then y, then z. degrees: ... x 3"""
    x, y, z = np.moveaxis(np.radians(np.asarray(degrees, "f8")), -1, 0)
    cx, sx, cy, sy, cz, sz = np.cos(x), np.sin(x), np.cos(y), np.sin(y), np.cos(z), np.sin(z)
    rows = ((cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx), (sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx), (-sy, cy * sx, cy * cx))
    return np.stack([np.stack(row, -1) for row in rows], -2)


def clean(name):
    """Bip01 L Finger01 -> L_Finger01"""
    return name.replace("Bip01 ", "").replace(" ", "_")


class Rig:
    """The bones of a file, with their animation if there is any. Everything in world space, in cm."""

    def __init__(self, root):
        self.objects = {c.values[0]: c for c in root.get("Objects").children}
        self.links = root.get("Connections").children
        self.models = {i: n for i, n in self.objects.items() if n.name == "Model"}
        # Bones also link to their part of the skin, which must not count as a parent
        self.parent = {c.values[1]: c.values[2] for c in self.links if c.values[0] == "OO" and c.values[1] in self.models and c.values[2] in self.models}
        self.by_name = {clean(n.title()): i for i, n in self.models.items()}
        curves = {}
        nodes = {}
        for c in self.links:
            if c.values[0] == "OP" and self.objects[c.values[1]].name == "AnimationCurveNode":
                nodes[c.values[1]] = (c.values[2], c.values[3])
        self.frames = 1
        for c in self.links:
            if c.values[0] == "OP" and self.objects[c.values[1]].name == "AnimationCurve" and c.values[2] in nodes:
                curve = self.objects[c.values[1]]
                times, keys = curve.get("KeyTime").values[0] / TICKS, curve.get("KeyValueFloat").values[0].astype("f8")
                if len(keys) > 2:
                    assert np.allclose(np.diff(times), 1 / FPS, atol=1e-4), "The animation isn't baked at 30 frames per second"
                    self.frames = max(self.frames, len(keys))
                curves[(*nodes[c.values[2]], "XYZ".index(c.values[3][-1]))] = keys
        self.curves = curves
        self.world = {}

    def track(self, model, what, default):
        """frames x 3"""
        out = np.repeat(self.models[model].prop(what, default)[None], self.frames, 0)
        for axis in range(3):
            keys = self.curves.get((model, what, axis))
            if keys is not None:
                out[:, axis] = keys if len(keys) == self.frames else keys[0]
        return out

    def globals(self, model):
        """Rotation (frames x 3 x 3) and position (frames x 3) of a bone in the world"""
        if model not in self.world:
            place = self.track(model, "Lcl Translation", (0, 0, 0))
            turn = euler(self.models[model].prop("PreRotation", (0, 0, 0))) @ euler(self.track(model, "Lcl Rotation", (0, 0, 0)))
            if self.parent.get(model) in self.models:
                r, p = self.globals(self.parent[model])
                place = p + np.einsum("fij,fj->fi", r, place)
                turn = r @ turn
            self.world[model] = turn, place
        return self.world[model]


# ---- Rotations ----

def quaternions(m):
    """Rotation matrices (... x 3 x 3) as x, y, z, w, without jumps between the two signs along the first axis"""
    from scipy.spatial.transform import Rotation
    shape = m.shape[:-2]
    q = Rotation.from_matrix(m.reshape(-1, 3, 3)).as_quat().reshape(*shape, 4)
    if q.ndim > 1:
        flip = np.cumprod(np.where((q[1:] * q[:-1]).sum(-1) < 0, -1.0, 1.0), 0)
        q[1:] *= flip[..., None]
    return q


def locals_of(world_turn, world_place):
    """From world space to the space of each bone's parent. bones x frames x ..."""
    turn, place = np.empty_like(world_turn), np.empty_like(world_place)
    for i, name in enumerate(BONES):
        if PARENTS[name] is None:
            turn[i], place[i] = world_turn[i], world_place[i]
        else:
            p = BONES.index(PARENTS[name])
            back = np.swapaxes(world_turn[p], -1, -2)
            turn[i] = back @ world_turn[i]
            place[i] = np.einsum("...ij,...j->...i", back, world_place[i] - world_place[p])
    return turn, place


# ---- glTF ----

class Glb:
    def __init__(self):
        self.blob = bytearray()
        self.json = {"asset": {"version": "2.0"}, "scene": 0, "buffers": [{}], "bufferViews": [], "accessors": []}

    def put(self, array, kind, component, target=None):
        self.blob.extend(b"\0" * (-len(self.blob) % 4))
        view = {"buffer": 0, "byteOffset": len(self.blob), "byteLength": array.nbytes}
        if target:
            view["target"] = target
        self.json["bufferViews"].append(view)
        self.blob.extend(array.tobytes())
        entry = {"bufferView": len(self.json["bufferViews"]) - 1, "componentType": component, "count": len(array), "type": kind}
        if kind in ("VEC3", "SCALAR") and component == 5126:
            entry["min"], entry["max"] = np.atleast_1d(array.min(0)).tolist(), np.atleast_1d(array.max(0)).tolist()
        self.json["accessors"].append(entry)
        return len(self.json["accessors"]) - 1

    def skeleton(self, turn, place):
        """turn, place: local pose of each bone (3 x 3, 3) in cm"""
        self.json["nodes"] = [{"name": name, "translation": (place[i] / 100).tolist(), "rotation": quaternions(turn[i]).tolist(), "children": [j for j, other in enumerate(BONES) if PARENTS[other] == name]} for i, name in enumerate(BONES)]
        for node in self.json["nodes"]:
            if not node["children"]:
                del node["children"]

    def skin(self, world_turn, world_place):
        back = np.zeros((len(BONES), 4, 4))
        back[:, 3, 3] = 1
        r = np.swapaxes(world_turn, -1, -2)
        back[:, :3, :3] = r
        back[:, :3, 3] = -np.einsum("bij,bj->bi", r, world_place / 100)
        self.json["skins"] = [{"joints": list(range(len(BONES))), "skeleton": 0, "inverseBindMatrices": self.put(np.swapaxes(back, 1, 2).reshape(-1, 16).astype("<f4"), "MAT4", 5126)}]

    def mesh(self, name, parts):
        """parts: material, points, normals, uv, bones (n x 4), weights (n x 4), triangles"""
        primitives = []
        self.json["materials"] = [{"name": part[0]} for part in parts]
        for index, (_, points, normals, uv, bones, weights, triangles) in enumerate(parts):
            primitives.append({"material": index, "indices": self.put(triangles.astype("<u4").reshape(-1), "SCALAR", 5125, 34963), "attributes": {
                "POSITION": self.put(points.astype("<f4"), "VEC3", 5126, 34962), "NORMAL": self.put(normals.astype("<f4"), "VEC3", 5126, 34962),
                "TEXCOORD_0": self.put(uv.astype("<f4"), "VEC2", 5126, 34962), "JOINTS_0": self.put(bones.astype("<u2"), "VEC4", 5123, 34962),
                "WEIGHTS_0": self.put(weights.astype("<f4"), "VEC4", 5126, 34962)}})
        self.json["meshes"] = [{"name": name, "primitives": primitives}]
        self.json["nodes"].append({"name": name, "mesh": 0, "skin": 0})
        self.json["scenes"] = [{"nodes": [0, len(self.json["nodes"]) - 1]}]

    def save(self, path):
        self.blob.extend(b"\0" * (-len(self.blob) % 4))
        self.json["buffers"][0]["byteLength"] = len(self.blob)
        head = json.dumps(self.json, separators=(",", ":")).encode()
        head += b" " * (-len(head) % 4)
        with open(path, "wb") as f:
            f.write(struct.pack("<III", 0x46546C67, 2, 28 + len(head) + len(self.blob)) + struct.pack("<II", len(head), 0x4E4F534A) + head + struct.pack("<II", len(self.blob), 0x004E4942) + self.blob)


# ---- People ----

def layer(geometry, name, values, index, corners, points, polygon_of):
    """One value per corner of each polygon, however the file stores it"""
    part = geometry.get(name)
    data = part.get(values).values[0]
    width = {"Normals": 3, "UV": 2}[values]
    data = data.reshape(-1, width)
    if part.get("ReferenceInformationType").values[0] == "IndexToDirect":
        data = data[part.get(index).values[0]]
    how = part.get("MappingInformationType").values[0]
    return data if how == "ByPolygonVertex" else data[points] if how in ("ByVertice", "ByVertex") else data[polygon_of]


def read_person(name):
    """The mesh and bind pose of one person, turned to look along x. Positions in cm."""
    root = read_fbx(os.path.join(PEOPLE, "avatars", name, name + ".fbx"))
    rig = Rig(root)
    geometry = root.get("Objects").get("Geometry")
    points = geometry.get("Vertices").values[0].reshape(-1, 3)
    raw = geometry.get("PolygonVertexIndex").values[0]
    ends = np.flatnonzero(raw < 0)
    corners = np.where(raw < 0, ~raw, raw)
    polygon_of = np.searchsorted(ends, np.arange(len(raw)))
    starts = np.concatenate(([0], ends[:-1] + 1))
    normals = layer(geometry, "LayerElementNormal", "Normals", "NormalsIndex", corners, corners, polygon_of)
    uv = layer(geometry, "LayerElementUV", "UV", "UVIndex", corners, corners, polygon_of).copy()
    uv[:, 1] = 1 - uv[:, 1]
    material = geometry.get("LayerElementMaterial").get("Materials").values[0]
    material = material[polygon_of] if len(material) > 1 else np.full(len(raw), material[0])

    # Skin: every cluster belongs to one bone
    mesh_model = next(i for i, n in rig.models.items() if n.values[2] == "Mesh")
    cluster_bone = {c.values[2]: c.values[1] for c in rig.links if c.values[0] == "OO" and c.values[1] in rig.models and rig.objects.get(c.values[2]) and rig.objects[c.values[2]].name == "Deformer"}
    weights = np.zeros((len(points), len(BONES)))
    turn, place = np.repeat(np.eye(3)[None], len(BONES), 0), np.zeros((len(BONES), 3))
    to_world = None
    for deformer in root.get("Objects").all("Deformer"):
        if deformer.values[2] != "Cluster":
            continue
        # FBX stores matrices for rows
        world = np.array(deformer.get("TransformLink").values[0]).reshape(4, 4)
        if to_world is None:
            to_world = np.array(deformer.get("Transform").values[0]).reshape(4, 4) @ world
        model = cluster_bone[deformer.values[0]]
        title = clean(rig.models[model].title())
        if title in PARENTS:
            assert np.allclose(world[:3, :3] @ world[:3, :3].T, np.eye(3), atol=1e-3) and np.linalg.det(world[:3, :3]) > 0, f"{name}: {title} is stretched or mirrored"
            turn[BONES.index(title)], place[BONES.index(title)] = TURN @ world[:3, :3].T, TURN @ world[3, :3]
        if deformer.get("Indexes") is None:
            continue
        while title not in PARENTS:
            model = rig.parent.get(model)
            title = clean(rig.models[model].title()) if model in rig.models else "Pelvis"
        weights[deformer.get("Indexes").values[0], BONES.index(title)] += deformer.get("Weights").values[0]
    points = (points + rig.models[mesh_model].prop("GeometricTranslation", (0, 0, 0))) @ to_world[:3, :3] + to_world[3, :3]
    normals = normals @ to_world[:3, :3]
    normals /= np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1e-9)
    points, normals = points @ TURN.T, normals @ TURN.T

    # A few points of two people belong to no bone. They follow their nearest neighbor.
    lost = weights.sum(1) < 0.5
    if lost.any():
        distance = np.linalg.norm(points[lost][:, None] - points[~lost][None], axis=2)
        weights[lost] = weights[~lost][distance.argmin(1)]
    # The four strongest bones of each point
    best = np.argsort(-weights, axis=1)[:, :4]
    strength = np.take_along_axis(weights, best, 1)
    strength[strength < 0.01] = 0
    strength /= strength.sum(1, keepdims=True)
    best[strength == 0] = 0

    slots = [rig.objects[c.values[1]].title() for c in rig.links if c.values[0] == "OO" and c.values[2] == mesh_model and rig.objects[c.values[1]].name == "Material"]
    parts = []
    for slot, title in enumerate(slots):
        triangles = []
        for start, end in zip(starts, ends):
            if material[start] == slot:
                triangles += [(start, k, k + 1) for k in range(start + 1, end)]
        if not triangles:
            continue
        used = np.unique(np.array(triangles))
        keys = np.concatenate((corners[used, None], np.rint(normals[used] * 500), np.rint(uv[used] * 8192)), 1).astype("i8")
        _, first, where = np.unique(keys, axis=0, return_index=True, return_inverse=True)
        renumber = np.zeros(len(raw), "i8")
        renumber[used] = where.reshape(-1)
        pick = used[first]
        triangles = renumber[np.array(triangles)]
        triangles = triangles[(triangles[:, 0] != triangles[:, 1]) & (triangles[:, 1] != triangles[:, 2]) & (triangles[:, 0] != triangles[:, 2])]
        parts.append((title.split("_", 1)[1], points[corners[pick]], normals[pick], uv[pick], best[corners[pick]], strength[corners[pick]], triangles))
    return turn, place, parts


def save_person(name):
    turn, place, parts = read_person(name)
    glb = Glb()
    glb.skeleton(*locals_of(turn, place))
    glb.skin(turn, place)
    glb.mesh("SK_" + name, [(p[0], p[1] / 100, *p[2:]) for p in parts])
    glb.save(os.path.join(OUT, "meshes", f"SK_{name}.glb"))
    every = np.concatenate([p[1] for p in parts])
    return {"height": round(float(every[:, 1].max()), 1), "low": round(float(every[:, 1].min()), 1), "parts": [p[0] for p in parts], "triangles": int(sum(len(p[6]) for p in parts)), "pelvis": round(float(place[1][1]), 1)}


# ---- Moves ----

# Loops that travel. The number of the foot that is in front at the start is the same in all of them, so they can be mixed.
WALKS = """m_walk_stroll_01 m_walk_slow_01 m_walk_neutral_01 m_walk_cool_01 m_walk_neutral m_walk_neutral_02 m_walk_fast_01 m_walk_drunk m_run_slow_01 m_run_neutral m_run_fast_01
f_walk_stroll_01 f_walk_slow_01 f_walk_cool_01 f_walk_self_assured f_walk_neutral_01 f_walk_neutral f_walk_neutral_02 f_walk_fast_01 f_run_slow_01 f_run_neutral f_run_fast_01""".split()
# Loops on the spot and single gestures
STANDS = """m_idle_neutral_01 m_idle_neutral_02 m_idle_breathe_01 m_idle_look_around_01 m_idle_look_around_02 m_idle_waiting_01 m_idle_shake_leg_01 m_idle_angry_01
m_cell_phone_talk_01 m_cell_phone_textmessage m_umbrella_idle_01 m_umbrella_idle_02 m_hold_bag_idle m_gestic_talk_neutral_01 m_gestic_talk_excited_01 m_gestic_talk_nervous_01
m_gestic_listen_neutral_01 m_gestic_laugh_low m_gestic_shrug_01 m_sit_chair_idle_neutral_01 m_sit_chair_breathe_01 m_take_picture m_wave_01 m_knock_door m_work_mid m_work_table
m_documents_take m_try_door_inwards m_dancing_cool m_crouch_idle m_crouch_in m_crouch_out
f_idle_neutral_01 f_idle_neutral_02 f_idle_breathe_01 f_idle_look_around_01 f_idle_waiting_01 f_idle_touch_hair_01 f_cell_phone_textmessage f_umbrella_idle_01 f_umbrella_idle_02
f_umbrella_talk_01 f_umbrella_listen_01 f_hold_bag_idle_01 f_gestic_talk_neutral_01 f_gestic_talk_excited_01 f_gestic_listen_neutral_01 f_gestic_laugh_low f_take_picture f_wave_01
f_sit_chair_idle_neutral_01""".split()
BASE = {"m": "Male_Adult_12", "f": "Female_Adult_11"}  # the bone lengths that the animations were made for


def save_move(name, base):
    """One animation on the smaller skeleton. Returns its numbers."""
    rig = Rig(read_fbx(os.path.join(PEOPLE, "moves", name + ".fbx")))
    turn, place = np.repeat(np.eye(3)[None, None], len(BONES), 0).repeat(rig.frames, 1), np.zeros((len(BONES), rig.frames, 3))
    for i, bone in enumerate(BONES):
        if bone != "Root":
            r, p = rig.globals(rig.by_name[bone])
            turn[i], place[i] = TURN @ r, p @ TURN.T
    turn, place = locals_of(turn, place)
    info = {"frames": rig.frames, "seconds": round((rig.frames - 1) / FPS, 4), "speed": 0.0}
    pelvis = BONES.index("Pelvis")
    gap = float(np.abs(turn[:, 0] - turn[:, -1]).max())
    if name in WALKS:
        # Walking on the spot: the way is taken out, the sway around it stays, so that feet stand still on the ground
        steps = rig.frames - 1
        way = place[pelvis, -1, 0] - place[pelvis, 0, 0]
        info["speed"] = round(way / info["seconds"], 2)
        place[pelvis, :, 0] -= np.arange(rig.frames) * way / steps
        for axis in (0, 2):
            place[pelvis, :, axis] -= place[pelvis, :-1, axis].mean()
        # Start when the left foot is farthest in front. The first wave of the distance between the feet tells when.
        feet = {}
        for side in SIDES:
            r, p = turn[pelvis], place[pelvis]
            for bone in ("Thigh", "Calf", "Foot"):
                i = BONES.index(f"{side}_{bone}")
                r, p = r @ turn[i], p + np.einsum("fij,fj->fi", r, place[i])
            feet[side] = p
        cycles = 2 if name == "m_walk_drunk" else 1
        wave = np.exp(-2j * np.pi * cycles * np.arange(steps) / steps)
        shift = int(round(-np.angle(((feet["L"] - feet["R"])[:-1, 0] * wave).sum()) / (2 * np.pi * cycles) * steps)) % steps
        order = (np.arange(rig.frames) + shift) % steps
        turn, place = turn[:, order], place[:, order]
        info["cycles"] = cycles
        # How much a standing foot slides, in cm per second
        slide = []
        for side in SIDES:
            foot = feet[side]
            speed = np.diff(foot[:, 0]) * FPS + info["speed"]
            low = foot[:-1, 1] < foot[:, 1].min() + 2.5
            slide.append(np.abs(speed[low]).mean())
        info["slide"] = round(float(np.mean(slide)), 1)
    info["gap"] = round(gap, 4)
    glb = Glb()
    base_turn, base_place = base
    glb.skeleton(*locals_of(base_turn, base_place))
    glb.skin(base_turn, base_place)
    # The importer only takes nodes for bones if a mesh hangs on them
    glb.mesh("Dummy", [("body", np.array(((0, 0, 0), (0, 0.01, 0), (0.01, 0, 0.0))), np.array(((0, 0, 1.0),) * 3), np.zeros((3, 2)), np.tile((1, 0, 0, 0), (3, 1)), np.tile((1.0, 0, 0, 0), (3, 1)), np.array(((0, 1, 2),)))])
    times = glb.put((np.arange(rig.frames) / FPS).astype("<f4"), "SCALAR", 5126)
    samplers, channels = [], []
    for i, bone in enumerate(BONES):
        if bone == "Root":
            continue
        tracks = [("rotation", glb.put(quaternions(turn[i]).astype("<f4"), "VEC4", 5126))]
        if bone == "Pelvis":
            tracks.append(("translation", glb.put((place[i] / 100).astype("<f4"), "VEC3", 5126)))
        for path, data in tracks:
            samplers.append({"input": times, "output": data, "interpolation": "LINEAR"})
            channels.append({"sampler": len(samplers) - 1, "target": {"node": i, "path": path}})
    glb.json["animations"] = [{"name": name, "samplers": samplers, "channels": channels}]
    glb.save(os.path.join(OUT, "moves", name + ".glb"))
    return info


# ---- Pictures ----

# The main character is eighteen and blond. His model has brown hair.
BLOND = "Male_Adult_11"


def make_blond(image):
    """Paints the hair and the eyebrows of a head picture (0 to 1, sRGB) blond. The strands keep their light and shadow."""
    from scipy.ndimage import gaussian_filter
    h, w, _ = image.shape
    y, x = np.mgrid[0:h, 0:w] / h
    side = np.abs(x - 0.5)
    light = image @ (0.3, 0.6, 0.1)

    def ramp(value, a, b):
        t = np.clip((value - a) / (b - a), 0, 1)
        return t * t * (3 - 2 * t)

    # Hair is darker than skin, grows around the face, and isn't inside the ears
    dark = ramp(gaussian_filter(light, w / 512), 0.68, 0.52)
    face = ramp(side, 0.2, 0.15) * ramp(y, 0.13, 0.17)
    ear = ramp(np.hypot((side - 0.258) / 0.055, (y - 0.355) / 0.075), 1.05, 0.85)
    neck = ramp(y, 0.38, 0.43) * ramp(side, 0.4, 0.34)  # the shadow under the jaw
    hair = dark * (1 - face) * (1 - ear) * (1 - neck) * ramp(y, 0.52, 0.42)
    brow = 0.4 * dark * ramp(np.hypot((side - 0.075) / 0.07, (y - 0.245) / 0.022), 1.1, 0.8)
    amount = np.maximum(hair, brow)[..., None]
    middle = np.median(light[hair > 0.9])
    strand = np.maximum(light / middle, 0.15)[..., None]
    strand = np.where(strand > 1, 1 + 0.42 * np.tanh((strand - 1) / 0.6), strand ** 0.9)
    blond = np.array((0.60, 0.485, 0.335)) * strand
    blond += np.array((0.05, 0.05, 0.05)) * np.clip(strand - 1, 0, 1)  # light tips
    return np.clip(image * (1 - amount) + blond * amount, 0, 1)


def save_pictures(name):
    """Hair pictures get color behind the see-through parts, so that small copies have no dark edges. Returns the color of the skin."""
    from PIL import Image
    from scipy.ndimage import binary_erosion, distance_transform_edt
    folder = os.path.join(PEOPLE, "avatars", name)
    skin = (0.5, 0.35, 0.25)
    # One person comes with the pictures of two. The mesh uses the ones whose number is in its material names.
    number = read_fbx(os.path.join(folder, name + ".fbx")).get("Objects").all("Material")[0].title().split("_")[0]
    pictures = {}
    for file in sorted(os.listdir(folder)):
        if not file.startswith(number) or not file.endswith(".png"):
            continue
        kind = file[len(number) + 1:-4]
        pictures[kind] = os.path.join(folder, file)
        if "opacity" in kind:
            image = np.asarray(Image.open(os.path.join(folder, file)).convert("RGBA")).copy()
            # Edges have wrong colors, and some opaque parts were never painted and are black
            painted = binary_erosion((image[..., 3] > 150) & (image[..., :3].max(-1) > 13), iterations=2)
            nearest = distance_transform_edt(~painted, return_distances=False, return_indices=True)
            image[..., :3] = image[..., :3][nearest[0], nearest[1]]
            pictures[kind] = os.path.join(OUT, "pictures", f"T_{name}_{kind}.png")
            Image.fromarray(image).save(pictures[kind], compress_level=4)
        elif kind == "head_color":
            image = np.asarray(Image.open(os.path.join(folder, file)).convert("RGB")).astype("f8") / 255
            h, w, _ = image.shape
            cheeks = image[int(h * 0.37):int(h * 0.44), int(w * 0.41):int(w * 0.59)].reshape(-1, 3)
            skin = tuple(np.round(np.median(cheeks, 0) ** 2.2, 4).tolist())
            if name == BLOND:
                pictures[kind] = os.path.join(OUT, "pictures", f"T_{name}_{kind}.png")
                Image.fromarray((make_blond(image) * 255).round().astype("u1")).save(pictures[kind], compress_level=4)
    return {"pictures": pictures, "skin": skin}


# ---- Things in hands ----
# In meters, z up, x to the front. The hand is at 0, 0, 0.

RIBS = 8
SPREAD = 0.53  # from the middle of the umbrella to its edge
TOP = 0.82  # above the hand


def canopy(radius, angle):
    """A point on the umbrella. Between the ribs the cloth hangs a little lower and shorter."""
    part = angle / (2 * math.pi) * RIBS % 1
    sag = math.sin(part * math.pi)
    r = radius * (1 - 0.055 * sag * (radius / SPREAD) ** 2)
    return np.array((r * math.cos(angle), r * math.sin(angle), TOP - 0.235 * (radius / SPREAD) ** 2.1 - 0.014 * sag * radius / SPREAD))


def umbrella(clear):
    from mesh import Mesh
    m = Mesh()
    cloth = "M_UmbrellaClear" if clear else "M_Umbrella"
    across, along = 4, 6
    points, normals, uv, triangles = [], [], [], []
    for i in range(RIBS * across + 1):
        for j in range(along + 1):
            angle, radius = i / (RIBS * across) * 2 * math.pi, SPREAD * max(j / along, 0.004)
            p = canopy(radius, angle)
            a, b = canopy(radius + 0.002, angle) - canopy(max(radius - 0.002, 0.0001), angle), canopy(radius, angle + 0.01) - canopy(radius, angle - 0.01)
            n = np.cross(a, b)
            points.append(p)
            normals.append(n / np.linalg.norm(n) * (1 if n[2] > 0 else -1))
            uv.append((i / across, radius / SPREAD))  # gores around, share of the way to the edge
    for i in range(RIBS * across):
        for j in range(along):
            a, b = i * (along + 1) + j, (i + 1) * (along + 1) + j
            triangles += [(a, b, b + 1), (a, b + 1, a + 1)]
    m.add(cloth, points, normals, uv, triangles)
    m._face_outward(cloth, len(points), triangles)
    metal = "M_UmbrellaRib"
    white = (0.8, 0.82, 0.85, 0) if clear else (0.12, 0.12, 0.13, 0)
    for i in range(RIBS):
        angle = i / RIBS * 2 * math.pi
        way = [canopy(SPREAD * share, angle) - (0, 0, 0.004) for share in (0.02, 0.35, 0.6, 0.82, 1.0)]
        for a, b in zip(way, way[1:]):
            m.tube(metal, a, b, 0.0022, 4, tint=white)
        m.tube(metal, (0, 0, TOP - 0.25), way[1] - (0, 0, 0.002), 0.0018, 4, tint=white)
        m.tube(metal, way[-1], way[-1] + (0, 0, -0.012) + 0.008 * np.array((math.cos(angle), math.sin(angle), 0)), 0.0035, 4, tint=white)
    # Shaft, tip and a curved handle
    m.tube("M_UmbrellaShaft", (0, 0, 0.05), (0, 0, TOP), 0.0055, 8, tint=white)
    m.tube(metal, (0, 0, TOP - 0.01), (0, 0, TOP + 0.055), 0.005, 6, radius_end=0.003, tint=white, caps=True)
    m.tube(metal, (0, 0, TOP - 0.27), (0, 0, TOP - 0.23), 0.011, 8, tint=white, caps=True)
    grip = (0.62, 0.64, 0.66, 0) if clear else (0.05, 0.035, 0.025, 0)
    m.tube(metal, (0, 0, -0.07), (0, 0, 0.075), 0.0105, 10, tint=grip, caps=True)
    bow = [(0.035 - 0.035 * math.cos(t), 0, -0.07 - 0.035 * math.sin(t)) for t in np.linspace(0, math.pi, 7)]
    for a, b in zip(bow, bow[1:]):
        m.tube(metal, a, b, 0.0105, 8, tint=grip)
    return m


def phone():
    """Lies flat: x to the front of the hand, z out of the screen"""
    from mesh import Mesh
    m = Mesh()
    w, h, d, r = 0.036, 0.076, 0.004, 0.009
    ring = [(sx * (h - r) + r * math.cos(t), sy * (w - r) + r * math.sin(t)) for sx, sy, first in ((1, 1, 0), (-1, 1, 90), (-1, -1, 180), (1, -1, 270)) for t in np.radians((first, first + 30, first + 60, first + 90))]
    case = (0.03, 0.03, 0.035, 0)
    for i, a in enumerate(ring):
        b = ring[(i + 1) % len(ring)]
        m.quad("M_PersonThing", (*b, -d), (*a, -d), (*a, d), (*b, d), tint=case)
    m.flat("M_PersonThing", [ring], -d, up=False, tint=case)
    m.flat("M_PersonThing", [ring], d, tint=case)
    x, y = h - 0.004, w - 0.003
    m.quad("M_PersonScreen", (-x, -y, d + 0.0004), (-x, y, d + 0.0004), (x, y, d + 0.0004), (x, -y, d + 0.0004), uv=((0, 1), (1, 1), (1, 0), (0, 0)))
    m.box("M_PersonThing", (0.055, -0.02, -d - 0.0025), (0.026, 0.026, 0.003), tint=(0.01, 0.01, 0.012, 0))
    return m


def shopping_bag(kind):
    """Hangs from the hand: the grips are at 0, the paper below"""
    from mesh import Mesh
    m = Mesh()
    wide, deep, high = ((0.30, 0.11, 0.34), (0.24, 0.10, 0.29), (0.36, 0.13, 0.27))[kind]
    paper, mark = (((0.72, 0.70, 0.66, 0.05), (0.75, 0.05, 0.12, 0)), ((0.03, 0.03, 0.035, 0.05), (0.85, 0.65, 0.25, 0)), ((0.85, 0.35, 0.45, 0.05), (0.95, 0.93, 0.9, 0)))[kind]
    top = -0.13
    x, y = wide / 2, deep / 2
    low = 0.94  # narrower at the bottom
    corners = [(x, -y), (x, y), (-x, y), (-x, -y)]
    for i, (ax, ay) in enumerate(corners):
        bx, by = corners[(i + 1) % 4]
        m.quad("M_PersonThing", (ax * low, ay * low, top - high), (bx * low, by * low, top - high), (bx, by, top), (ax, ay, top), tint=paper)
        m.quad("M_PersonThing", (bx * low, by * low, top - high + 0.002), (ax * low, ay * low, top - high + 0.002), (ax, ay, top), (bx, by, top), tint=[c * 0.5 for c in paper])
    m.quad("M_PersonThing", (-x * low, -y * low, top - high), (x * low, -y * low, top - high), (x * low, y * low, top - high), (-x * low, y * low, top - high), tint=paper)
    # A simple mark on both sides: a disc over a bar
    for side in (1, -1):
        disc = [(side * 0.045 * math.cos(t), math.sin(t) * 0.045) for t in np.linspace(0, 2 * math.pi, 21)[:-1]]
        middle = top - high * 0.42

        def at(px, pz, lift=0.0015):
            share = (top - pz) / high
            return (px, side * (y * (1 - (1 - low) * share) + lift), pz)

        points = [at(px, middle + pz) for px, pz in disc]
        m.add("M_PersonThing", points, (0, side, 0), np.zeros((len(points), 2)), [(0, i, i + 1) for i in range(1, len(points) - 1)], tint=mark)
        m._face_outward("M_PersonThing", len(points), [(0, i, i + 1) for i in range(1, len(points) - 1)])
        a, b = at(side * 0.06, middle - 0.075), at(-side * 0.06, middle - 0.075)
        m.quad("M_PersonThing", b if side > 0 else b, a if side > 0 else a, (a[0], a[1], a[2] + 0.012), (b[0], b[1], b[2] + 0.012), tint=mark)
        # Cord
        way = [(side * 0 + sx * (0.06 * math.cos(t) + 0.0), side * (y * 0.25 + 0.0), top - 0.02 + 0.145 * math.sin(t)) for t, sx in ((0, 1), (0.6, 1), (1.1, 1), (math.pi / 2, 1), (math.pi - 1.1, 1), (math.pi - 0.6, 1), (math.pi, 1))]
        for a, b in zip(way, way[1:]):
            m.tube("M_PersonThing", a, b, 0.0028, 5, tint=[c * 0.8 for c in mark])
    return m


def courier_bag():
    """A stiff backpack for deliveries. The origin is at the bone between the shoulder blades, x points forward out of the chest."""
    from mesh import Mesh
    m = Mesh()
    dark, trim = (0.022, 0.024, 0.03, 0.1), (0.09, 0.1, 0.12, 0)

    def shell(center, size, radius, tint):
        """A box with rounded upright edges and slanted top"""
        x, y, z = (v / 2 for v in size)
        ring = [(sx * (x - radius) + radius * math.cos(t), sy * (y - radius) + radius * math.sin(t)) for sx, sy, first in ((1, 1, 0), (-1, 1, 90), (-1, -1, 180), (1, -1, 270)) for t in np.radians((first, first + 30, first + 60, first + 90))]
        steps = ((-z, 0.90), (-z + 0.02, 1.0), (z - 0.025, 1.0), (z, 0.9))
        rings = [[(center[0] + px * k, center[1] + py * k, center[2] + pz) for px, py in ring] for pz, k in steps]
        n = len(ring)
        points, normals, triangles = [], [], []
        for level, row in enumerate(rings):
            for (px, py, pz) in row:
                out = np.array((px - center[0], py - center[1], (0.02 if level == 3 else -0.02 if level == 0 else 0)))
                points.append((px, py, pz))
                normals.append(out / np.linalg.norm(out))
        for level in range(3):
            for i in range(n):
                a, b = level * n + i, level * n + (i + 1) % n
                triangles += [(a, b, b + n), (a, b + n, a + n)]
        m.add("M_PersonThing", points, normals, np.zeros((len(points), 2)), triangles, tint=tint)
        m._face_outward("M_PersonThing", len(points), triangles)
        m.flat("M_PersonThing", [[p[:2] for p in rings[3]]], rings[3][0][2], tint=tint)
        m.flat("M_PersonThing", [[p[:2] for p in rings[0]]], rings[0][0][2], up=False, tint=tint)

    shell((-0.215, 0, -0.08), (0.19, 0.33, 0.44), 0.035, dark)
    shell((-0.325, 0, -0.155), (0.05, 0.27, 0.24), 0.02, trim)
    # The top is rolled up and held by two straps with buckles
    m.tube("M_PersonThing", (-0.215, -0.152, 0.148), (-0.215, 0.152, 0.148), 0.043, 14, tint=dark, caps=True)
    for y in (-0.09, 0.09):
        over = [(-0.215 + 0.046 * math.cos(t), y, 0.148 + 0.046 * math.sin(t)) for t in np.linspace(0.2, math.pi, 7)] + [(-0.3145, y, 0.09), (-0.3145, y, -0.03)]
        for a, b in zip(over, over[1:]):
            a, b = np.array(a), np.array(b)
            half = np.array((0, 0.014, 0))
            m.quad("M_PersonThing", a - half, a + half, b + half, b - half, tint=trim)
            m.quad("M_PersonThing", b - half, b + half, a + half, a - half, tint=trim)
        m.box("M_PersonThing", (-0.3185, y, 0.03), (0.012, 0.038, 0.022), tint=(0.35, 0.36, 0.38, 0))
    # The light strip that makes the hero easy to find
    m.box("M_PersonGlow", (-0.3535, 0, -0.19), (0.006, 0.2, 0.008))
    for side in (-1, 1):
        m.box("M_PersonGlow", (-0.215, side * 0.1665, -0.2), (0.12, 0.005, 0.008))
        # Straps over the shoulders
        way = [(-0.13, side * 0.105, 0.10), (-0.06, side * 0.115, 0.165), (0.02, side * 0.12, 0.155), (0.085, side * 0.115, 0.06), (0.095, side * 0.12, -0.05), (0.05, side * 0.16, -0.15), (-0.06, side * 0.175, -0.2), (-0.14, side * 0.15, -0.22)]
        for a, b in zip(way, way[1:]):
            a, b = np.array(a), np.array(b)
            across = np.array((0, 0.022, 0.0))
            out = np.cross(b - a, across)
            out *= 0.004 / np.linalg.norm(out)
            for sign in (1, -1):
                m.quad("M_PersonThing", a - across + out * sign, a + across + out * sign, b + across + out * sign, b - across + out * sign, tint=trim)
                m.quad("M_PersonThing", b - across + out * sign, b + across + out * sign, a + across + out * sign, a - across + out * sign, tint=trim)
    return m


def save_things():
    folder = os.path.join(OUT, "things")
    os.makedirs(folder, exist_ok=True)
    things = {"SM_Umbrella": umbrella(False), "SM_UmbrellaClear": umbrella(True), "SM_Phone": phone(), "SM_CourierBag": courier_bag()}
    things.update({f"SM_ShoppingBag_{'ABC'[kind]}": shopping_bag(kind) for kind in range(3)})
    for name, mesh in things.items():
        mesh.save(os.path.join(folder, name + ".glb"), name)
        print(name, mesh.triangle_count(), "triangles", [b.round(3).tolist() for b in mesh.bounds()])


def main(what):
    if not what or "things" in what:
        save_things()
    os.makedirs(os.path.join(OUT, "meshes"), exist_ok=True)
    os.makedirs(os.path.join(OUT, "pictures"), exist_ok=True)
    os.makedirs(os.path.join(OUT, "moves"), exist_ok=True)
    if not what or "moves" in what:
        moves = {}
        base = {kind: read_person(name)[:2] for kind, name in BASE.items()}
        for name in WALKS + STANDS:
            moves[name] = save_move(name, base[name[0]])
            print(name, moves[name])
        with open(os.path.join(OUT, "moves.json"), "w") as f:
            json.dump(moves, f, indent=1)
    people = {}
    for name in sorted(os.listdir(os.path.join(PEOPLE, "avatars"))):
        if os.path.isdir(os.path.join(PEOPLE, "avatars", name)) and (not what or name in what):
            people[name] = save_person(name) | save_pictures(name)
            print(name, people[name]["height"], people[name]["triangles"], people[name]["skin"])
    if people:
        file = os.path.join(OUT, "people.json")
        if what and os.path.exists(file):  # only some of them: the others stay
            with open(file) as f:
                people = json.load(f) | people
        with open(file, "w") as f:
            json.dump(people, f, indent=1)


if __name__ == "__main__":
    main(sys.argv[1:])
