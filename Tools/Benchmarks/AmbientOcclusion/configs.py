#!/usr/bin/env python3
"""Writes the configuration lists AmbientOcclusionBench runs.

  configs.py <output folder>
spatial.json   one frame, no temporal pass: every sample count, filter and GTAO preset
motion.json    the temporal pass on, and off, a subset: still and moving runs
timing.json    GPU time: with and without the filter, bent normals and the temporal pass
"""
import json
import sys
from pathlib import Path

SAMPLES = (4, 6, 8, 12, 16, 24, 32)


def gtao(quality, temporal=False, **extra):
    return {"node": {"method": "gtao", "quality": quality, "temporal": temporal, **extra}}


def cortao(samples, filter_name, bent=True, temporal=False, **extra):
    return {"node": {"method": "cortao", "samples": samples, "filter": filter_name, "bentNormals": bent, "temporal": temporal, **extra}}


def named(name, config):
    return {"name": name, **config}


spatial = [named(f"gtao_{q}", gtao(q)) for q in ("medium", "high", "ultra")]
spatial += [named(f"gtao_high_steps{n}", gtao("high", steps=n)) for n in (4, 6, 8, 12, 24)]
spatial += [named(f"cortao_{n}_{f}", cortao(n, f)) for n in SAMPLES for f in ("none", "small", "large", "engine")]
spatial += [named(f"cortao_{n}_large_wide", cortao(n, "large", screenRadius=0.5)) for n in (8, 16, 32)]

temporal = [named(f"gtao_{q}_t", gtao(q, True)) for q in ("medium", "high", "ultra")]
temporal += [named(f"cortao_{n}_{f}_t", cortao(n, f, temporal=True)) for n in (4, 8, 16, 32) for f in ("none", "large", "engine")]

motion = temporal + [named(f"gtao_{q}", gtao(q)) for q in ("medium", "high", "ultra")]
motion += [named(f"cortao_{n}_{f}", cortao(n, f)) for n in (8, 16, 32) for f in ("none", "large", "engine")]

timing = [named(f"gtao_{q}{'_t' if t else ''}", gtao(q, t)) for q in ("medium", "high", "ultra") for t in (False, True)]
timing += [named(f"gtao_high_steps{n}", gtao("high", steps=n)) for n in (6, 12, 24)]
for n in SAMPLES:
    for f in ("none", "small", "large", "engine"):
        timing.append(named(f"cortao_{n}_{f}", cortao(n, f)))
    for f in ("none", "large"):
        timing.append(named(f"cortao_{n}_{f}_flat", cortao(n, f, bent=False)))
    for f in ("none", "large", "engine"):
        timing.append(named(f"cortao_{n}_{f}_t", cortao(n, f, temporal=True)))

if __name__ == "__main__":
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for name, configs in (("spatial", spatial), ("motion", motion), ("timing", timing)):
        (out / f"{name}.json").write_text(json.dumps(configs))
        print(name, len(configs))
