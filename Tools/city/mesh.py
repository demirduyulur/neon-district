"""Builds meshes and saves them as .glb files for Unreal.

Axes and units are Unreal's, but in meters: x north, y east, z up. Front faces are counterclockwise when seen from
outside in a map view with north up and east to the right. Every material name becomes a material slot in Unreal.

uv    meters for tiling materials, or a place in a texture (0 to 1, v runs down) for signs and goods
ids   two free numbers from 0 to 1. The first is random for each building or window, the second is how brightly it's lit.
tint  color that multiplies the material, linear, 0 to 1. The fourth number is dirt: 0 clean, 1 dirty.
"""
import json
import math
import struct

import numpy as np
from mapbox_earcut import triangulate_float64


class Mesh:
    def __init__(self):
        self.parts = {}  # material -> lists of arrays
        self.counts = {}

    def add(self, material, points, normals, uv, triangles, ids=(0, 0), tint=(1, 1, 1, 0)):
        """points and normals: n x 3, uv: n x 2, triangles: m x 3. ids and tint: one for all points, or one per point."""
        points = np.asarray(points, "f8").reshape(-1, 3)
        n = len(points)
        part = self.parts.setdefault(material, ([], [], [], [], [], []))
        start = self.counts.get(material, 0)
        part[0].append(points)
        part[1].append(np.broadcast_to(np.asarray(normals, "f8"), (n, 3)))
        part[2].append(np.broadcast_to(np.asarray(uv, "f8"), (n, 2)))
        part[3].append(np.broadcast_to(np.asarray(ids, "f8"), (n, 2)))
        part[4].append(np.broadcast_to(np.asarray(tint, "f8"), (n, 4)))
        part[5].append(np.asarray(triangles, "i8").reshape(-1, 3) + start)
        self.counts[material] = start + n

    def quad(self, material, a, b, c, d, uv=None, ids=(0, 0), tint=(1, 1, 1, 0)):
        """Corners counterclockwise from outside: bottom left, bottom right, top right, top left.
        Without uv, the texture is laid out in meters from the bottom left corner."""
        a, b, c, d = (np.asarray(p, "f8") for p in (a, b, c, d))
        # x north, y east, z up is left-handed, so the cross product points inward unless the order is swapped
        normal = np.cross(d - a, b - a)
        length = np.linalg.norm(normal)
        if length < 1e-9:
            normal = np.cross(d - a, c - a)
            length = np.linalg.norm(normal) or 1
        if uv is None:
            w, h = np.linalg.norm(b - a), np.linalg.norm(d - a)
            uv = ((0, h), (w, h), (w, 0), (0, 0))
        self.add(material, (a, b, c, d), normal / length, uv, ((0, 1, 2), (0, 2, 3)), ids, tint)

    def box(self, material, center, size, yaw=0, ids=(0, 0), tint=(1, 1, 1, 0), faces="nsewtb", uv=None):
        """size along x, y and z. center is the middle of the bottom. faces: north, south, east, west, top, bottom."""
        x, y, z = (s / 2 for s in size)
        c, s = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))

        def p(px, py, pz):
            return (center[0] + px * c - py * s, center[1] + px * s + py * c, center[2] + pz)

        h = size[2]
        sides = {
            "n": (p(x, y, 0), p(x, -y, 0), p(x, -y, h), p(x, y, h)),
            "s": (p(-x, -y, 0), p(-x, y, 0), p(-x, y, h), p(-x, -y, h)),
            "e": (p(-x, y, 0), p(x, y, 0), p(x, y, h), p(-x, y, h)),
            "w": (p(x, -y, 0), p(-x, -y, 0), p(-x, -y, h), p(x, -y, h)),
            "t": (p(-x, -y, h), p(-x, y, h), p(x, y, h), p(x, -y, h)),
            "b": (p(x, -y, 0), p(x, y, 0), p(-x, y, 0), p(-x, -y, 0)),
        }
        for face in faces:
            self.quad(material, *sides[face], uv=uv, ids=ids, tint=tint)

    def tube(self, material, a, b, radius, sides=8, radius_end=None, ids=(0, 0), tint=(1, 1, 1, 0), caps=False):
        """A round bar from a to b. radius_end makes it a cone."""
        a, b = np.asarray(a, "f8"), np.asarray(b, "f8")
        r2 = radius if radius_end is None else radius_end
        axis = b - a
        length = np.linalg.norm(axis)
        if length < 1e-9:
            return
        axis /= length
        u = np.cross(axis, (0, 0, 1) if abs(axis[2]) < 0.9 else (1, 0, 0))
        u /= np.linalg.norm(u)
        v = np.cross(axis, u)
        turn = np.linspace(0, 2 * math.pi, sides + 1)
        out = np.cos(turn)[:, None] * u + np.sin(turn)[:, None] * v
        points = np.concatenate((a + out * radius, b + out * r2))
        around = turn * max(radius, r2)
        uv = np.concatenate((np.stack((around, np.full(sides + 1, length)), 1), np.stack((around, np.zeros(sides + 1)), 1)))
        triangles = []
        for i in range(sides):
            j, k = i, i + sides + 1
            triangles += [(j, j + 1, k + 1), (j, k + 1, k)]
        self.add(material, points, np.concatenate((out, out)), uv, triangles, ids, tint)
        self._face_outward(material, len(points), triangles)
        if caps:
            for middle, r, sign in ((a, radius, -1), (b, r2, 1)):
                ring = middle + out[:-1] * r
                self.add(material, np.concatenate(([middle], ring)), axis * sign, (0.5, 0.5), [(0, 1 + i, 1 + (i + 1) % sides) for i in range(sides)], ids, tint)
                self._face_outward(material, sides + 1, [(0, 1 + i, 1 + (i + 1) % sides) for i in range(sides)])

    def _face_outward(self, material, count, triangles):
        """Turns around the triangles added last if they don't match their normals."""
        part = self.parts[material]
        p, n, t = part[0][-1], part[1][-1], np.asarray(triangles, "i8")
        cross = np.cross(p[t[:, 2]] - p[t[:, 0]], p[t[:, 1]] - p[t[:, 0]])
        wrong = np.einsum("ij,ij->i", cross, n[t[:, 0]]) < 0
        t = t.copy()
        t[wrong] = t[wrong][:, (0, 2, 1)]
        part[5][-1] = t + self.counts[material] - count

    def flat(self, material, rings, z=0.0, up=True, uv_origin=(0, 0), ids=(0, 0), tint=(1, 1, 1, 0)):
        """A level or sloping surface. rings: outer ring and holes, as (x, y) or (x, y, z). The texture is laid out in meters."""
        rings = [np.asarray(r, "f8") for r in rings if len(r) > 2]
        if not rings:
            return
        points = np.concatenate(rings)
        ends = np.cumsum([len(r) for r in rings]).astype("u4")
        triangles = triangulate_float64(points[:, :2].copy(), ends).reshape(-1, 3).astype("i8")
        if not len(triangles):
            return
        if points.shape[1] == 2:
            points = np.column_stack((points, np.full(len(points), float(z))))
        uv = np.column_stack((points[:, 1] - uv_origin[1], uv_origin[0] - points[:, 0]))
        self.add(material, points, (0, 0, 1 if up else -1), uv, triangles, ids, tint)
        self._face_outward(material, len(points), triangles)

    def append(self, other, move=(0, 0, 0), yaw=0, scale=1.0):
        """Adds another mesh, scaled, then turned clockwise by yaw degrees (as seen from above), then moved."""
        c, s = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
        turn = np.array(((c, s, 0), (-s, c, 0), (0, 0, 1)))  # for rows
        for material, part in other.parts.items():
            for p, n, uv, ids, tint, t in zip(*part[:5], self._local_triangles(other, material)):
                self.add(material, p * scale @ turn + np.asarray(move, "f8"), n @ turn, uv, t, ids, tint)

    @staticmethod
    def _local_triangles(mesh, material):
        start = 0
        for p, t in zip(mesh.parts[material][0], mesh.parts[material][5]):
            yield t - start
            start += len(p)

    def triangle_count(self):
        return sum(len(t) for part in self.parts.values() for t in part[5])

    def bounds(self):
        points = np.concatenate([p for part in self.parts.values() for p in part[0]])
        return points.min(0), points.max(0)

    def save(self, path, name=None):
        """glTF is y up, so x stays, z becomes y and y becomes z. That also turns the triangles the right way around."""
        name = name or str(path).rsplit("/", 1)[-1].rsplit(".", 1)[0]
        g = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"name": name, "mesh": 0}], "meshes": [{"name": name, "primitives": []}],
             "materials": [], "buffers": [{}], "bufferViews": [], "accessors": []}
        blob = bytearray()

        def put(array, kind, component, target):
            blob.extend(b"\0" * (-len(blob) % 4))
            g["bufferViews"].append({"buffer": 0, "byteOffset": len(blob), "byteLength": array.nbytes, "target": target})
            blob.extend(array.tobytes())
            item = {"bufferView": len(g["bufferViews"]) - 1, "componentType": component, "count": len(array), "type": kind}
            if kind == "VEC3":
                item["min"], item["max"] = array.min(0).tolist(), array.max(0).tolist()
            if component == 5121:
                item["normalized"] = True
            g["accessors"].append(item)
            return len(g["accessors"]) - 1

        for material in sorted(self.parts):
            p, n, uv, ids, tint, t = (np.concatenate(a) for a in self.parts[material])
            g["materials"].append({"name": material})
            g["meshes"][0]["primitives"].append({
                "attributes": {
                    "POSITION": put(p[:, (0, 2, 1)].astype("<f4"), "VEC3", 5126, 34962),
                    "NORMAL": put(n[:, (0, 2, 1)].astype("<f4"), "VEC3", 5126, 34962),
                    "TEXCOORD_0": put(uv.astype("<f4"), "VEC2", 5126, 34962),
                    "TEXCOORD_1": put(ids.astype("<f4"), "VEC2", 5126, 34962),
                    "COLOR_0": put(np.clip(np.rint(tint * 255), 0, 255).astype("u1"), "VEC4", 5121, 34962),
                },
                "indices": put(t.astype("<u4").reshape(-1), "SCALAR", 5125, 34963),
                "material": len(g["materials"]) - 1,
            })
        blob.extend(b"\0" * (-len(blob) % 4))
        g["buffers"][0]["byteLength"] = len(blob)
        head = json.dumps(g, separators=(",", ":")).encode()
        head += b" " * (-len(head) % 4)
        with open(path, "wb") as f:
            f.write(struct.pack("<III", 0x46546C67, 2, 28 + len(head) + len(blob)) + struct.pack("<II", len(head), 0x4E4F534A) + head + struct.pack("<II", len(blob), 0x004E4942) + blob)
