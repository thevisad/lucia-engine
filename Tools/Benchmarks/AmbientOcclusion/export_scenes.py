#!/usr/bin/env python3
"""Writes the ambient occlusion benchmark's scenes as plain triangles.

Every scene is generated here or comes from content committed in this repository:
GTAO's test fixtures, Tests/Projects/PerformanceBenchmark (Interior, City) and Fox.glb
of Tests/EditorHarness/rg2-gate1-content (license beside the file).

  export_scenes.py <output folder> [scene ...]
"""
import importlib.util
import json
import math
import re
import struct
import sys
from pathlib import Path

import numpy as np

REPO = Path(__file__).resolve().parents[3]
BENCH = REPO / "Tests/Projects/PerformanceBenchmark"
WIDTH, HEIGHT, FPS = 1920, 1080, 60


def box(lo, hi):
    (x0, y0, z0), (x1, y1, z1) = lo, hi
    quads = [((x0, y0, z0), (x0, y1, z0), (x1, y1, z0), (x1, y0, z0)), ((x1, y0, z1), (x1, y1, z1), (x0, y1, z1), (x0, y0, z1)),
             ((x0, y0, z1), (x0, y1, z1), (x0, y1, z0), (x0, y0, z0)), ((x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)),
             ((x0, y1, z0), (x0, y1, z1), (x1, y1, z1), (x1, y1, z0)), ((x0, y0, z1), (x0, y0, z0), (x1, y0, z0), (x1, y0, z1))]
    return np.array([[q[0], q[1], q[2], q[0], q[2], q[3]] for q in quads], np.float32).reshape(-1, 3)


def sphere(radius=0.5, slices=96, stacks=48):
    a = np.linspace(0, 2 * np.pi, slices + 1)
    b = np.linspace(0, np.pi, stacks + 1)
    p = np.stack([np.outer(np.sin(b), np.cos(a)), np.outer(np.cos(b), np.ones_like(a)), np.outer(np.sin(b), np.sin(a))], -1) * radius
    q = np.stack([p[:-1, :-1], p[1:, :-1], p[1:, 1:], p[:-1, :-1], p[1:, 1:], p[:-1, 1:]], 2)
    return q.reshape(-1, 3).astype(np.float32)


def cylinder(a, b, radius, slices=16):
    a, b = np.array(a, float), np.array(b, float)
    axis = (b - a) / np.linalg.norm(b - a)
    u = np.cross(axis, [1, 0, 0] if abs(axis[0]) < 0.9 else [0, 1, 0])
    u /= np.linalg.norm(u)
    v = np.cross(axis, u)
    t = np.linspace(0, 2 * np.pi, slices + 1)
    ring = radius * (np.outer(np.cos(t), u) + np.outer(np.sin(t), v))
    p, q = a + ring, b + ring
    tris = np.stack([p[:-1], q[:-1], q[1:], p[:-1], q[1:], p[1:]], 1)
    return tris.reshape(-1, 3).astype(np.float32)


def quaternion_matrix(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def transform(position=(0, 0, 0), rotation=(0, 0, 0, 1), scale=(1, 1, 1)):
    m = np.zeros((3, 4))
    m[:, :3] = quaternion_matrix(rotation) @ np.diag(scale)
    m[:, 3] = position
    return m


def look(position, yaw, pitch):
    """World to view for a left-handed, +Z forward, +Y up camera; a positive pitch looks up."""
    yaw, pitch = math.radians(yaw), math.radians(pitch)
    f = np.array([math.sin(yaw) * math.cos(pitch), math.sin(pitch), math.cos(yaw) * math.cos(pitch)])
    r = np.cross([0, 1, 0], f)
    r /= np.linalg.norm(r)
    u = np.cross(f, r)
    m = np.eye(4)
    m[:3, :3] = [r, u, f]
    m[:3, 3] = -m[:3, :3] @ np.array(position, float)
    return m


def perspective(fov_y, aspect, near, far):
    c = 1 / math.tan(math.radians(fov_y) / 2)
    m = np.zeros((4, 4))
    m[0, 0], m[1, 1] = c / aspect, c
    m[2, 2], m[2, 3], m[3, 2] = -near / (far - near), near * far / (far - near), 1
    return m


def orthographic(half, near, far):
    m = np.eye(4)
    m[0, 0] = m[1, 1] = 1 / half
    m[2, 2], m[2, 3] = -1 / (far - near), far / (far - near)
    return m


class Scene:
    def __init__(self, radius=1.5, thickness=1.0, size=(WIDTH, HEIGHT)):
        self.radius, self.thickness, self.size = radius, thickness, size
        self.meshes, self.instances, self.frames, self.ranges, self.transforms, self.vertices = {}, [], [], [], [], []

    def mesh(self, key, build):
        if key not in self.meshes:
            vertices = build()
            self.meshes[key] = len(self.ranges)
            self.ranges.append((sum(len(v) for v in self.vertices), len(vertices)))
            self.vertices.append(vertices)
        return self.meshes[key]

    def add(self, key, build, *matrices):
        self.instances.append((self.mesh(key, build), len(self.transforms), len(matrices)))
        self.transforms.extend(matrices)

    def static(self, key, vertices):
        self.add(key, lambda: vertices, transform())

    def cube(self, *matrices):
        self.add("cube", lambda: box((-0.5,) * 3, (0.5,) * 3), *matrices)

    def ball(self, *matrices):
        self.add("sphere", sphere, *matrices)

    def frame(self, view, proj, near, far):
        self.frames.append({"view": view.T.reshape(-1).tolist(), "proj": proj.T.reshape(-1).tolist(), "near": near, "far": far})

    def camera(self, position, yaw, pitch, fov=60, near=0.1, far=300):
        self.frame(look(position, yaw, pitch), perspective(fov, self.size[0] / self.size[1], near, far), near, far)

    def write(self, folder):
        folder.mkdir(parents=True, exist_ok=True)
        vertices = np.concatenate(self.vertices)
        with open(folder / "scene.bin", "wb") as f:
            f.write(vertices.astype("<f4").tobytes())
            f.write(np.array(self.transforms, "<f4").reshape(-1, 12).tobytes())
        meta = {"width": self.size[0], "height": self.size[1], "radius": self.radius, "thickness": self.thickness,
                "vertexCount": len(vertices), "transformCount": len(self.transforms),
                "meshes": [{"first": a, "count": b} for a, b in self.ranges],
                "instances": [{"mesh": m, "transform": t, "frames": n} for m, t, n in self.instances], "frames": self.frames}
        (folder / "scene.json").write_text(json.dumps(meta))
        triangles = sum(self.ranges[m][1] // 3 for m, _, _ in self.instances)
        print(f"{folder.name}: {triangles} triangles, {len(self.instances)} instances, {len(self.frames)} frames")


# GTAO's calibration fixtures (Engine/Tests/GtaoComputeTests.cpp, PresetsAgreeOnOcclusionAmount) as geometry.
def fixture(build):
    s = Scene(radius=2.0, thickness=0.5, size=(1024, 1024))
    s.static("geometry", build())
    s.frame(np.eye(4), orthographic(2, 0.1, 100), 0.1, 100)
    return s


def step():
    return fixture(lambda: np.concatenate([box((-9, -9, 4.5), (0, 9, 9)), box((0, -9, 5.0), (9, 9, 9))]))


def dome():
    return fixture(lambda: np.concatenate([box((-9, -9, 6), (9, 9, 9)), sphere(0.75, 256, 128) + np.float32([0, 0, 5.2])]))


def trench():
    return fixture(lambda: np.concatenate([box((-9, -9, 5), (9, -0.5, 9)), box((-9, 0.5, 5), (9, 9, 9)), box((-9, -0.5, 5.6), (9, 0.5, 9))]))


def corner():
    """A floor and one wall: occlusion has a closed form."""
    s = Scene()
    s.static("geometry", np.concatenate([box((-60, -1, -60), (60, 0, 60)), box((-60, 0, 4), (60, 60, 5))]))
    s.camera((0, 1.6, 0), 0, -14)
    return s


def read_scene(path):
    entities, current = [], None
    for line in path.read_text().splitlines():
        if line.startswith("[entity"):
            current = {}
            entities.append(current)
        elif current is not None and " = " in line:
            key, value = line.split(" = ", 1)
            current[key] = value
    return entities


def vector(text):
    return [float(v) for v in re.findall(r"-?[0-9.]+(?:e-?[0-9]+)?", text)]


def entity_matrix(e):
    return transform(vector(e["Transform.position"]), vector(e["Transform.rotation"]), vector(e["Transform.scale"]))


def interior_geometry(s):
    for e in read_scene(BENCH / "Assets/Scenes/Interior.scene"):
        if e.get("MeshRenderer.meshPrimitive") == "Cube":
            s.cube(entity_matrix(e))
        elif e.get("MeshRenderer.meshPrimitive") == "Sphere":
            s.ball(entity_matrix(e))


def interior(pose):
    def build():
        s = Scene()
        interior_geometry(s)
        s.camera(*pose, far=150)
        return s
    return build


def interior_objects():
    """Objects slide over the floor of the hall at 1 to 4 m/s; the camera is still."""
    s = Scene()
    interior_geometry(s)
    frames = 96
    t = np.arange(frames) / FPS
    path = [(-4, -9, 2.0, 0), (2, -8, -1.0, 0), (-1, -6.2, 0, 3.0), (4.5, -7, 0, 2.0), (-3, -4.2, 4.0, 0), (0.4, -7.4, 0.8, 0.8)]
    for i, (x, z, vx, vz) in enumerate(path):
        size = 0.4 + 0.15 * (i % 3)
        matrices = [transform((x + vx * k, size / 2, z + vz * k), scale=(size,) * 3) for k in t]
        (s.ball if i % 2 else s.cube)(*matrices)
    for _ in range(frames):
        s.camera((0, 3, -11.5), 0, -14, far=150)
    return s


def interior_pan():
    """The camera pans at 45 degrees a second and moves at 1.5 m/s."""
    s = Scene()
    interior_geometry(s)
    for k in range(96):
        s.camera((-3 + 1.5 * k / FPS, 1.7, -9), -20 + 45 * k / FPS, -8, far=150)
    return s


def building(index):
    spec = importlib.util.spec_from_file_location("benchmark", REPO / "Tools/Benchmarks/Scenes/benchmark.py")
    module = importlib.util.module_from_spec(spec)
    sys.path.insert(0, str(REPO / "Tools/Benchmarks/Scenes"))
    spec.loader.exec_module(module)
    import base64
    doc = module.building_gltf(index)
    data = base64.b64decode(doc["buffers"][0]["uri"].split(",", 1)[1])
    n, count = doc["accessors"][0]["count"], doc["accessors"][2]["count"]
    positions = np.frombuffer(data, "<f4", n * 3).reshape(-1, 3)
    indices = np.frombuffer(data, "<u4", count, doc["bufferViews"][2]["byteOffset"])
    return positions[indices]


def city_geometry(s):
    for e in read_scene(BENCH / "Assets/Scenes/City.scene"):
        mesh = re.search(r"Building(\d+)", e.get("MeshRenderer.meshAsset", ""))
        if mesh:
            index = int(mesh.group(1))
            s.add(f"building{index}", lambda i=index: building(i), entity_matrix(e))
        elif e.get("MeshRenderer.meshPrimitive") == "Cube":
            s.cube(entity_matrix(e))
    s.static("ground", box((-900, -1, -900), (900, 0, 900)))


def city(pose):
    def build():
        s = Scene()
        city_geometry(s)
        s.camera(*pose, far=2000)
        return s
    return build


# The benchmark project's own "street" pose stands inside a building, so the street is here.
STREET = ((2.5, 1.7, -288), 14, 6)


def city_walk():
    """Walking down the street at 1.4 m/s while looking round at 20 degrees a second."""
    s = Scene()
    city_geometry(s)
    (x, y, z), yaw, pitch = STREET
    for k in range(96):
        s.camera((x, y, z + 1.4 * k / FPS), yaw - 10 + 20 * k / FPS, pitch, far=2000)
    return s


def thin():
    """Thin things in front of a floor and a wall: a fence, wires, blades, a ladder, a table and chairs' legs."""
    rng = np.random.default_rng(7)
    s = Scene()
    parts = [box((-10, -1, -4), (10, 0, 5)), box((-10, 0, 5), (10, 5, 5.3))]
    for x in np.arange(-5, -1.5, 0.12):
        parts.append(box((x, 0, 3.2), (x + 0.02, 1.1, 3.22)))
    parts += [box((-5, 0.25, 3.18), (-1.5, 0.3, 3.24)), box((-5, 0.95, 3.18), (-1.5, 1.0, 3.24))]
    for y in (1.5, 1.8, 2.1, 2.4):
        parts.append(cylinder((-6, y, 4.6), (6, y + 0.1, 4.7), 0.006))
    for _ in range(1500):
        x, z = rng.uniform(-1.2, 1.2), rng.uniform(1.0, 3.4)
        h, lean, w, a = rng.uniform(0.12, 0.35), rng.uniform(-0.12, 0.12, 2), rng.uniform(0.004, 0.01), rng.uniform(0, np.pi)
        d = np.array([np.cos(a), 0, np.sin(a)]) * w
        base, tip = np.array([x, 0, z]), np.array([x + lean[0], h, z + lean[1]])
        parts.append(np.float32([base - d, base + d, tip]))
    for x in (2.2, 3.9):
        for z in (2.0, 2.9):
            parts.append(box((x, 0, z), (x + 0.05, 0.72, z + 0.05)))
    parts.append(box((2.1, 0.72, 1.9), (4.05, 0.76, 3.05)))
    for k in range(7):
        y = 0.3 + 0.3 * k
        parts.append(cylinder((4.6, y, 4.1 + y / 3), (5.0, y, 4.1 + y / 3), 0.015))
    parts += [cylinder((4.6, 0, 4.1), (4.6, 2.4, 4.9), 0.02), cylinder((5.0, 0, 4.1), (5.0, 2.4, 4.9), 0.02)]
    s.static("geometry", np.concatenate(parts).astype(np.float32))
    s.camera((0, 1.5, -2.2), 0, -8, far=100)
    return s


def fox_mesh():
    data = (REPO / "Tests/EditorHarness/rg2-gate1-content/Assets/Models/Fox/Fox.glb").read_bytes()
    length = struct.unpack_from("<I", data, 12)[0]
    doc = json.loads(data[20:20 + length])
    blob = data[20 + length + 8:]
    primitive = doc["meshes"][0]["primitives"][0]
    accessor = doc["accessors"][primitive["attributes"]["POSITION"]]
    view = doc["bufferViews"][accessor["bufferView"]]
    offset = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
    positions = np.ndarray((accessor["count"], 3), "<f4", blob, offset, (view.get("byteStride", 12), 4)).copy()
    if "indices" in primitive:
        ia = doc["accessors"][primitive["indices"]]
        iv = doc["bufferViews"][ia["bufferView"]]
        kind = {5123: "<u2", 5125: "<u4"}[ia["componentType"]]
        positions = positions[np.frombuffer(blob, kind, ia["count"], iv.get("byteOffset", 0) + ia.get("byteOffset", 0))]
    positions *= np.float32([1, 1, -1]) * np.float32(0.01)  # right-handed centimeters to left-handed meters
    positions[:, 1] -= positions[:, 1].min()
    return positions


def foxes():
    """A group of foxes on the ground (bind pose)."""
    rng = np.random.default_rng(11)
    s = Scene()
    s.static("ground", box((-40, -1, -40), (40, 0, 40)))
    for i in range(24):
        yaw = rng.uniform(0, 2 * np.pi)
        x, z = -2.4 + 0.95 * (i % 6) + rng.uniform(-0.15, 0.15), 1.2 + 1.1 * (i // 6) + rng.uniform(-0.15, 0.15)
        s.add("fox", fox_mesh, transform((x, 0, z), (0, math.sin(yaw / 2), 0, math.cos(yaw / 2))))
    s.camera((0, 1.5, -1.6), 0, -14, far=100)
    return s


def poses(scene):
    manifest = json.loads((BENCH / "benchmark.json").read_text())
    return {p["name"]: (p["position"], p["yawDeg"], p["pitchDeg"]) for p in manifest["scenes"][scene]["poses"]}


SCENES = {"step": step, "dome": dome, "trench": trench, "corner": corner, "thin": thin, "foxes": foxes,
          "interior_objects": interior_objects, "interior_pan": interior_pan, "city_walk": city_walk}
SCENES.update({f"interior_{name}": interior(pose) for name, pose in poses("Interior").items()})
SCENES.update({"city_street": city(STREET), "city_rooftop": city(poses("City")["rooftop"])})

if __name__ == "__main__":
    out = Path(sys.argv[1])
    for name in sys.argv[2:] or SCENES:
        SCENES[name]().write(out / name)
