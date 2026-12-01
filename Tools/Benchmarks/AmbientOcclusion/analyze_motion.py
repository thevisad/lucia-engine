#!/usr/bin/env python3
"""Scores the still and moving runs of motion.json.

  analyze_motion.py <scenes folder> <output folder> <result.json>

Still scenes: error against the reference while the history settles, and flicker: the
absolute change of a pixel between consecutive frames (90 to 95).
Moving scenes: error against each frame's own reference. In interior_objects the camera
is still, so the pixels whose reference occlusion changed between frames 72 and 88 are
where a moving object left (released) or arrived; the mean signed error there is the trail.
"""
import json
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np

from aolib import Reference, bent_angles, edge_band, load_ao, scene_info, score

STILL = ("interior_hall", "interior_closeup", "city_street", "thin", "foxes")
MOVING = ("interior_objects", "interior_pan", "city_walk")
SETTLE = (0, 1, 3, 7, 15, 31, 63, 95)
LAST = (90, 91, 92, 93, 94, 95)


def still(args):
    scenes, out, scene = args
    info = scene_info(scenes / scene)
    h, w = info["height"], info["width"]
    ref = Reference(out / scene, 0, 1, h, w)
    edge = edge_band(ref.depth, info["frames"][0]["proj"])
    folder = out / f"{scene}_still"
    result = {}
    for path in sorted(folder.glob("*_95.f16")):
        name = path.stem[:-3]
        row = {"settle_hard": {}, "settle_falloff": {}}
        for k in SETTLE:
            v = load_ao(folder / f"{name}_{k}.f16", h, w)[..., 3]
            row["settle_hard"][k] = score(v, ref.hard[..., 3], ref.mask)["rmse"]
            row["settle_falloff"][k] = score(v, ref.falloff[..., 3], ref.mask)["rmse"]
        final = load_ao(path, h, w)
        row["final_hard"] = score(final[..., 3], ref.hard[..., 3], ref.mask)
        row["final_falloff"] = score(final[..., 3], ref.falloff[..., 3], ref.mask)
        row["final_edge_hard"] = score(final[..., 3], ref.hard[..., 3], edge)
        row["bent_hard"] = bent_angles(final[..., :3], ref.hard[..., :3], ref.mask)
        stack = np.stack([load_ao(folder / f"{name}_{k}.f16", h, w)[..., 3][ref.mask] for k in LAST])
        change = np.abs(np.diff(stack, axis=0))
        row["flicker"] = {"mean": float(change.mean()), "p99": float(np.percentile(change, 99)),
                          "over_2": float((change > 2 / 255).mean()), "over_8": float((change > 8 / 255).mean())}
        result[name] = row
    return f"still/{scene}", result


def moving(args):
    scenes, out, scene = args
    info = scene_info(scenes / scene)
    h, w = info["height"], info["width"]
    folder = out / scene
    refs = {k: Reference(folder, k, 1, h, w) for k in (56, 72, 88, 89)}
    result = {}
    same = refs[88].mask & refs[89].mask & (np.abs(refs[88].depth - refs[89].depth) < 1e-5)
    change_16 = refs[88].hard[..., 3] - refs[72].hard[..., 3]
    on_floor = refs[88].mask & refs[72].mask & (np.abs(refs[88].depth - refs[72].depth) < 1e-5)
    released, arrived = on_floor & (change_16 > 0.03), on_floor & (change_16 < -0.03)
    for path in sorted(folder.glob("*_88.f16")):
        name = path.stem[:-3]
        row = {"hard": [], "falloff": [], "edge_hard": [], "bent_hard": []}
        for k in (56, 72, 88):
            r = refs[k]
            ao = load_ao(folder / f"{name}_{k}.f16", h, w)
            edge = edge_band(r.depth, info["frames"][k]["proj"])
            row["hard"].append(score(ao[..., 3], r.hard[..., 3], r.mask))
            row["falloff"].append(score(ao[..., 3], r.falloff[..., 3], r.mask))
            row["edge_hard"].append(score(ao[..., 3], r.hard[..., 3], edge))
            row["bent_hard"].append(bent_angles(ao[..., :3], r.hard[..., :3], r.mask))
        a = load_ao(folder / f"{name}_88.f16", h, w)[..., 3]
        b = load_ao(folder / f"{name}_89.f16", h, w)[..., 3]
        if scene == "interior_objects":
            step = np.abs((b - a) - (refs[89].hard[..., 3] - refs[88].hard[..., 3]))[same]
            row["flicker"] = {"mean": float(step.mean()), "p99": float(np.percentile(step, 99))}
            for label, mask in (("released", released), ("arrived", arrived)):
                row[label] = {"pixels": int(mask.sum()), "hard": score(a, refs[88].hard[..., 3], mask), "falloff": score(a, refs[88].falloff[..., 3], mask)}
        result[name] = row
    return f"moving/{scene}", result


def run(job):
    return still(job[1:]) if job[0] == "still" else moving(job[1:])


if __name__ == "__main__":
    scenes, out = Path(sys.argv[1]), Path(sys.argv[2])
    jobs = [("still", scenes, out, s) for s in STILL] + [("moving", scenes, out, s) for s in MOVING]
    with ProcessPoolExecutor(8) as pool:
        Path(sys.argv[3]).write_text(json.dumps(dict(pool.map(run, jobs))))
