#!/usr/bin/env python3
"""Scores the spatial runs: one frame, no temporal pass, against both references.

  analyze_spatial.py <scenes folder> <output folder> <result.json>
"""
import json
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np

from aolib import Reference, bent_angles, edge_band, load_ao, scene_info, score

SCENES = ("step", "dome", "trench", "corner", "thin", "foxes", "interior_closeup", "interior_hall", "interior_corner",
          "city_street", "city_rooftop")
POWERS = np.round(np.concatenate([np.arange(0.4, 1, 0.1), np.arange(1, 3.01, 0.1)]), 2)


def scene_scores(args):
    scenes, out, scene = args
    info = scene_info(scenes / scene)
    h, w = info["height"], info["width"]
    ref = Reference(out / scene, 0, 1, h, w)
    edge = edge_band(ref.depth, info["frames"][0]["proj"])
    result = {}
    for path in sorted((out / scene).glob("*_0.f16")):
        ao = load_ao(path, h, w)
        v = ao[..., 3]
        row = {"hard": score(v, ref.hard[..., 3], ref.mask), "falloff": score(v, ref.falloff[..., 3], ref.mask),
               "edge_hard": score(v, ref.hard[..., 3], edge), "edge_falloff": score(v, ref.falloff[..., 3], edge),
               "bent_hard": bent_angles(ao[..., :3], ref.hard[..., :3], ref.mask),
               "bent_falloff": bent_angles(ao[..., :3], ref.falloff[..., :3], ref.mask),
               "finite": bool(np.isfinite(ao).all())}
        clipped = np.clip(v[ref.mask], 1e-4, 1).astype(np.float64)
        for key in ("hard", "falloff"):
            target = getattr(ref, key)[..., 3][ref.mask].astype(np.float64)
            row[f"mse_power_{key}"] = [float(((clipped ** p - target) ** 2).mean()) for p in POWERS]
        result[path.stem[:-2]] = row
    result["_edge_share"] = float(edge.sum() / ref.mask.sum())
    return scene, result


if __name__ == "__main__":
    scenes, out = Path(sys.argv[1]), Path(sys.argv[2])
    with ProcessPoolExecutor(6) as pool:
        results = dict(pool.map(scene_scores, [(scenes, out, s) for s in SCENES if (out / s).is_dir()]))
    Path(sys.argv[3]).write_text(json.dumps({"powers": POWERS.tolist(), "scenes": results}))
