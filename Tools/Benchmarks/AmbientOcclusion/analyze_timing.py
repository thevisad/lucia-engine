#!/usr/bin/env python3
"""GPU time of every configuration: median of the rounds' medians, with the spread of the rounds.

  analyze_timing.py <timing folder of one scene> <result.json>

A round folder holds timings.csv (name, frame, pass, milliseconds) and pmon_before.txt and
pmon_after.txt. A round is "quiet" when neither shows another process using shaders.
"""
import collections
import json
import sys
from pathlib import Path

import numpy as np


def shader_load(path):
    load = 0
    for line in path.read_text().splitlines():
        fields = line.split()
        if fields and not line.startswith("#") and fields[3].isdigit() and "AmbientOcc" not in fields[-1]:
            load = max(load, int(fields[3]))
    return load


def read_round(folder):
    rows = collections.defaultdict(lambda: collections.defaultdict(dict))
    for line in (folder / "timings.csv").read_text().splitlines():
        name, frame, label, ms = line.split(",")
        rows[name][int(frame)][label.rsplit(".", 1)[-1]] = float(ms)
    return rows


if __name__ == "__main__":
    folder = Path(sys.argv[1])
    rounds = [r for r in sorted(folder.glob("round_*")) if (r / "timings.csv").exists() and (r / "pmon_after.txt").exists()]
    result = {"rounds": {}, "configs": {}}
    per_config = collections.defaultdict(lambda: collections.defaultdict(list))
    for r in rounds:
        before, after = shader_load(r / "pmon_before.txt"), shader_load(r / "pmon_after.txt")
        quiet = before == 0 and after == 0
        result["rounds"][r.name] = {"before": before, "after": after, "quiet": quiet}
        for name, frames in read_round(r).items():
            totals = np.array([sum(p.values()) for p in frames.values()])
            passes = {p: float(np.median([f[p] for f in frames.values() if p in f])) for p in next(iter(frames.values()))}
            per_config[name]["rounds"].append({"round": r.name, "quiet": quiet, "median": float(np.median(totals)), "p90": float(np.percentile(totals, 90)),
                                               "slow_frames": float((totals > 1.1 * np.median(totals)).mean()), "passes": passes})
    for name, data in per_config.items():
        rows = data["rounds"]
        medians = np.array([x["median"] for x in rows])
        quiet = np.array([x["median"] for x in rows if x["quiet"]])
        result["configs"][name] = {
            "ms": float(np.median(medians)), "min": float(medians.min()), "max": float(medians.max()), "rounds": len(rows),
            "quiet_ms": float(np.median(quiet)) if len(quiet) else None, "quiet_rounds": len(quiet),
            "slow_frames": float(np.mean([x["slow_frames"] for x in rows])),
            "passes": {p: float(np.median([x["passes"].get(p, 0) for x in rows])) for p in rows[0]["passes"]}}
    Path(sys.argv[2]).write_text(json.dumps(result))
