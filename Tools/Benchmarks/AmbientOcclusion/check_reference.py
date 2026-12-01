#!/usr/bin/env python3
"""Checks AmbientOcclusionBench's ray-traced reference against two things it shares nothing with:
the closed form of a floor beside one infinite wall, and a brute-force CPU tracer.

  check_reference.py <scenes folder> <output folder>
"""
import sys
from pathlib import Path

import numpy as np

from aolib import Reference, linear_depth, scene_info


def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def closed_form(distance, radius):
    c = np.clip(distance / radius, 0, 1)
    hard = (np.arccos(c) - c * np.sqrt(1 - c * c)) / np.pi
    z = (np.arange(20000) + 0.5) / 20000
    fade = np.empty_like(distance)
    for i, d in enumerate(distance):
        ok = z > d / radius
        fade[i] = (2 * np.sqrt(1 - z[ok] ** 2) / np.pi * (1 - smoothstep(0.4 * radius, radius, d / z[ok]))).sum() / 20000
    return hard, fade


def world_points(info, ref):
    f = info["frames"][0]
    view = np.array(f["view"]).reshape(4, 4).T
    proj = np.array(f["proj"]).reshape(4, 4).T
    h, w = ref.depth.shape
    x = (np.arange(w) + 0.5) / w * 2 - 1
    y = 1 - (np.arange(h) + 0.5) / h * 2
    z = linear_depth(ref.depth.astype(np.float64), f["proj"])
    scale = 1.0 if f["proj"][15] > 0.5 else z
    p = np.stack([x[None, :] / proj[0, 0] * scale, y[:, None] / proj[1, 1] * scale, z], -1)
    return (p - view[:3, 3]) @ view[:3, :3]


def check_corner(scenes, out):
    info = scene_info(scenes / "corner")
    ref = Reference(out / "corner", 0, 1, info["height"], info["width"])
    p = world_points(info, ref)
    floor = ref.mask & (ref.normal[..., 1] > 0.99) & (np.abs(p[..., 1]) < 1e-3) & (p[..., 2] < 4) & (p[..., 2] > 4 - 1.4 * info["radius"])
    d = 4 - p[floor][:, 2]
    pick = np.linspace(0, len(d) - 1, 4000).astype(int)
    hard, fade = closed_form(d[pick], info["radius"])
    for name, values, exact in (("hard", ref.hard[..., 3], hard), ("falloff", ref.falloff[..., 3], fade)):
        got = 1 - values[floor][pick]
        e = got - exact
        print(f"closed form {name}: {len(pick)} floor pixels, mean traced {got.mean():.5f} exact {exact.mean():.5f}, "
              f"rmse {np.sqrt((e * e).mean()):.5f}, worst {np.abs(e).max():.5f}")


def triangles(info, folder):
    raw = np.fromfile(folder / "scene.bin", "<f4")
    v = raw[:info["vertexCount"] * 3].reshape(-1, 3).astype(np.float64)
    t = raw[info["vertexCount"] * 3:].reshape(-1, 3, 4).astype(np.float64)
    parts = []
    for i in info["instances"]:
        m, r = t[i["transform"]], info["meshes"][i["mesh"]]
        parts.append(v[r["first"]:r["first"] + r["count"]] @ m[:, :3].T + m[:, 3])
    return np.concatenate(parts).reshape(-1, 3, 3)


def nearest(origin, directions, tri, limit):
    """Nearest hit distance of each direction (Moeller-Trumbore), or infinity; and the triangle."""
    a, e1, e2 = tri[:, 0], tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]
    s = origin - a
    q = np.cross(s, e1)
    best, which = np.full(len(directions), np.inf), np.full(len(directions), -1)
    for k, d in enumerate(directions):
        p = np.cross(d, e2)
        det = (e1 * p).sum(-1)
        with np.errstate(divide="ignore", invalid="ignore"):
            u = (s * p).sum(-1) / det
            v = (q @ d) / det
            t = (q * e2).sum(-1) / det
        ok = (np.abs(det) > 1e-14) & (u >= 0) & (v >= 0) & (u + v <= 1) & (t > 1e-9) & (t < limit)
        if ok.any():
            j = np.flatnonzero(ok)[t[ok].argmin()]
            best[k], which[k] = t[j], j
    return best, which


def check_brute_force(scenes, out, name, pixels, rays):
    info = scene_info(scenes / name)
    ref = Reference(out / name, 0, 1, info["height"], info["width"])
    tri = triangles(info, scenes / name)
    f = info["frames"][0]
    view = np.array(f["view"]).reshape(4, 4).T
    proj = np.array(f["proj"]).reshape(4, 4).T
    eye = -view[:3, :3].T @ view[:3, 3]
    rng = np.random.default_rng(3)
    inside = ref.mask & (ref.hard[..., 3] < 0.97)
    ys, xs = np.nonzero(inside)
    pick = rng.choice(len(ys), pixels, replace=False)
    errors = {"hard": [], "falloff": [], "depth": []}
    for y, x in zip(ys[pick], xs[pick]):
        h, w = ref.depth.shape
        d = np.array([((x + 0.5) / w * 2 - 1) / proj[0, 0], (1 - (y + 0.5) / h * 2) / proj[1, 1], 1.0]) @ view[:3, :3]
        length = np.linalg.norm(d)
        t, j = nearest(eye, (d / length)[None], tri, 1e9)
        errors["depth"].append(t[0] / length / linear_depth(float(ref.depth[y, x]), f["proj"]) - 1)
        n = np.cross(tri[j[0], 1] - tri[j[0], 0], tri[j[0], 2] - tri[j[0], 0])
        n /= np.linalg.norm(n)
        n = -n if n @ d > 0 else n
        point = eye + d / length * t[0] + n * 1e-5
        u = np.cross(n, [1, 0, 0] if abs(n[0]) < 0.9 else [0, 1, 0])
        u /= np.linalg.norm(u)
        v = np.cross(n, u)
        a, b = (np.arange(rays) + rng.random()) / rays, np.mod(np.arange(rays) * 0.6180339887498949 + rng.random(), 1)
        r, phi = np.sqrt(a), 2 * np.pi * b
        directions = (r * np.cos(phi))[:, None] * u + (r * np.sin(phi))[:, None] * v + np.sqrt(1 - a)[:, None] * n
        near = np.linalg.norm(tri.mean(1) - point, axis=-1) - np.linalg.norm(tri - tri.mean(1, keepdims=True), axis=-1).max(-1) < info["radius"]
        hit, _ = nearest(point, directions, tri[near], info["radius"])
        errors["hard"].append(np.isinf(hit).mean() - ref.hard[y, x, 3])
        fade = np.where(np.isinf(hit), 1.0, smoothstep(0.4 * info["radius"], info["radius"], np.where(np.isinf(hit), 0, hit)))
        errors["falloff"].append(fade.mean() - ref.falloff[y, x, 3])
    for key, values in errors.items():
        e = np.array(values)
        print(f"brute force {name} {key}: {pixels} pixels, {rays} rays, {len(tri)} triangles: mean {e.mean():+.5f} rmse {np.sqrt((e * e).mean()):.5f} worst {np.abs(e).max():.5f}")


def check_noise(scenes, out, name):
    info = scene_info(scenes / name)
    a = Reference(out / name, 0, 1, info["height"], info["width"])
    b = Reference(out / name, 0, 2, info["height"], info["width"])
    for key in ("hard", "falloff"):
        e = (getattr(a, key)[..., 3] - getattr(b, key)[..., 3])[a.mask]
        print(f"noise {name} {key}: two seeds differ by rmse {np.sqrt((e * e).mean()):.5f}, so one has about {np.sqrt((e * e).mean() / 2):.5f}")


if __name__ == "__main__":
    scenes, out = Path(sys.argv[1]), Path(sys.argv[2])
    check_corner(scenes, out)
    check_brute_force(scenes, out, "thin", 150, 2048)
    check_brute_force(scenes, out, "interior_closeup", 25, 1024)
    for name in ("thin", "interior_closeup"):
        check_noise(scenes, out, name)
