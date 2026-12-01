"""Reading and scoring the output of AmbientOcclusionBench."""
import json
from pathlib import Path

import numpy as np


def scene_info(folder):
    meta = json.loads((Path(folder) / "scene.json").read_text())
    return meta


def load_float(path, shape):
    return np.fromfile(path, "<f4").reshape(shape)


def load_ao(path, height, width):
    """A dumped View.GTAO: world bent normal in xyz, visibility in w."""
    return np.fromfile(path, "<f2").reshape(height, width, 4).astype(np.float32)


class Reference:
    def __init__(self, folder, frame, seed, height, width):
        folder = Path(folder)
        shape = (height, width, 4)
        self.hard = load_float(folder / f"ref_hard_{frame}_s{seed}.f32", shape)
        self.falloff = load_float(folder / f"ref_falloff_{frame}_s{seed}.f32", shape)
        self.depth = load_float(folder / f"depth_{frame}.f32", (height, width))
        self.normal = load_float(folder / f"normal_{frame}.f32", shape)[..., :3]
        self.mask = self.depth > 0


def linear_depth(raw, proj):
    """View depth of a reverse-Z device depth; proj is the column-major list of scene.json."""
    if proj[15] > 0.5:
        return (raw - proj[14]) / proj[10]
    with np.errstate(divide="ignore"):
        return proj[14] / (raw - proj[10])


def edge_band(depth, proj, pixels=3, relative=0.04):
    """Pixels within `pixels` of a depth step larger than `relative` of the nearer depth."""
    z = linear_depth(depth, proj)
    z = np.where(depth > 0, z, 1e9)
    step = np.zeros(depth.shape, bool)
    for axis in (0, 1):
        a = np.moveaxis(z, axis, 0)
        d = np.abs(a[1:] - a[:-1]) > relative * np.minimum(a[1:], a[:-1])
        s = np.moveaxis(step, axis, 0)
        s[1:] |= d
        s[:-1] |= d
    for _ in range(pixels - 1):
        grown = step.copy()
        grown[1:] |= step[:-1]
        grown[:-1] |= step[1:]
        grown[:, 1:] |= step[:, :-1]
        grown[:, :-1] |= step[:, 1:]
        step = grown
    return step & (depth > 0)


def score(visibility, reference, mask):
    if not mask.any():
        return None
    e = (visibility - reference)[mask].astype(np.float64)
    a = np.abs(e)
    return {"occlusion": float(1 - visibility[mask].mean(dtype=np.float64)), "ref_occlusion": float(1 - reference[mask].mean(dtype=np.float64)),
            "rmse": float(np.sqrt((e * e).mean())), "mae": float(a.mean()), "bias": float(-e.mean()),
            "p99": float(np.percentile(a, 99)), "over_0.1": float((a > 0.1).mean())}


def bent_angles(bent, reference, mask):
    n = np.linalg.norm(bent, axis=-1)
    r = np.linalg.norm(reference, axis=-1)
    ok = mask & (n > 0.5) & (r > 0.5)
    if not ok.any():
        return None
    d = np.clip((bent[ok] * reference[ok]).sum(-1) / (n[ok] * r[ok]), -1, 1)
    deg = np.degrees(np.arccos(d))
    return {"mean_deg": float(deg.mean()), "p99_deg": float(np.percentile(deg, 99)), "share": float(ok.sum() / mask.sum())}


def fit_intensity(pairs):
    """The exponent p that minimizes the summed squared error of v**p over (visibility, reference, mask) triples."""
    best = None
    for p in np.concatenate([np.arange(0.2, 1, 0.05), np.arange(1, 4.01, 0.1)]):
        total = sum(float((((np.clip(v, 1e-4, 1) ** p - r)[m].astype(np.float64)) ** 2).mean()) for v, r, m in pairs)
        if best is None or total < best[1]:
            best = (float(p), total)
    return best[0]
