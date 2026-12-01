#!/usr/bin/env python3
"""Full-size comparison pictures: GTAO | CORTAO | reference.

  pictures.py <scenes folder> <output folder> <pictures folder>
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from aolib import Reference, load_ao, scene_info

FONT = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", 26)


def gray(v):
    return np.repeat(((np.clip(v, 0, 1) * 255 + 0.5).astype(np.uint8))[..., None], 3, 2)


def normals(n):
    return ((np.clip(n, -1, 1) * 0.5 + 0.5) * 255).astype(np.uint8)


def sheet(panels, path):
    """Panels side by side at full size, each with its label on a strip above it."""
    strips = []
    for label, image in panels:
        h, w = image.shape[:2]
        head = Image.new("RGB", (w, 40), (20, 20, 20))
        ImageDraw.Draw(head).text((8, 4), label, fill=(255, 255, 255), font=FONT)
        strips.append(np.concatenate([np.asarray(head), image]))
        strips.append(np.full((h + 40, 4, 3), 90, np.uint8))
    Image.fromarray(np.concatenate(strips[:-1], 1)).save(path)


class Run:
    def __init__(self, scenes, out, scene, folder=None, frame=0):
        info = scene_info(scenes / scene)
        self.h, self.w, self.frame = info["height"], info["width"], frame
        self.folder = out / (folder or scene)
        self.ref = Reference(out / scene, frame if folder is None else 0, 1, self.h, self.w)

    def ao(self, name):
        a = load_ao(self.folder / f"{name}_{self.frame}.f16", self.h, self.w)
        a[~self.ref.mask] = (0, 0, 0, 1)
        return a

    def occlusion(self, name):
        return gray(self.ao(name)[..., 3])

    def reference(self, kind="hard"):
        return gray(np.where(self.ref.mask, getattr(self.ref, kind)[..., 3], 1))


def main(scenes, out, pics):
    pics.mkdir(parents=True, exist_ok=True)
    stills = ["step", "dome", "trench", "corner", "thin", "foxes", "interior_closeup", "interior_hall", "interior_corner", "city_street", "city_rooftop"]
    for s in stills:
        r = Run(scenes, out, s)
        sheet([("GTAO High, one frame", r.occlusion("gtao_high")), ("CORTAO 16 + its 13-tap filter, one frame", r.occlusion("cortao_16_large")),
               ("reference, hard radius", r.reference()), ("reference, GTAO falloff", r.reference("falloff"))], pics / f"oneframe_{s}.png")
    for s in ("interior_hall", "interior_closeup", "city_street", "thin", "foxes"):
        r = Run(scenes, out, s, f"{s}_still", 95)
        sheet([("GTAO Medium, temporal", r.occlusion("gtao_medium_t")), ("GTAO High, temporal", r.occlusion("gtao_high_t")),
               ("CORTAO 8 + filter, temporal", r.occlusion("cortao_8_large_t")), ("CORTAO 16 + filter, temporal", r.occlusion("cortao_16_large_t")),
               ("reference, hard radius", r.reference())], pics / f"temporal_{s}.png")
        r = Run(scenes, out, s, f"{s}_still", 95)
        sheet([("GTAO High bent normal, temporal", normals(r.ao("gtao_high_t")[..., :3])), ("CORTAO 16 + filter bent normal, temporal", normals(r.ao("cortao_16_large_t")[..., :3])),
               ("reference bent normal, hard radius", normals(r.ref.hard[..., :3]))], pics / f"bent_{s}.png")
    for s in ("interior_objects", "interior_pan", "city_walk"):
        r = Run(scenes, out, s, None, 88)
        sheet([("GTAO Medium, temporal, frame 88", r.occlusion("gtao_medium_t")), ("CORTAO 8 + filter, temporal, frame 88", r.occlusion("cortao_8_large_t")),
               ("CORTAO 16 + filter, no temporal", r.occlusion("cortao_16_large")), ("reference of frame 88, hard radius", r.reference())], pics / f"moving_{s}.png")
    for s in ("thin", "interior_hall", "foxes"):
        r = Run(scenes, out, s)
        sheet([("GTAO High, 3 taps (shipping)", r.occlusion("gtao_high")), ("6 taps", r.occlusion("gtao_high_steps6")), ("24 taps", r.occlusion("gtao_high_steps24")),
               ("reference, GTAO falloff", r.reference("falloff"))], pics / f"ladder_gtao_{s}.png")
        sheet([(f"CORTAO {n} + filter", r.occlusion(f"cortao_{n}_large")) for n in (4, 8, 16, 32)] + [("reference, hard radius", r.reference())], pics / f"ladder_cortao_{s}.png")


if __name__ == "__main__":
    main(*map(Path, sys.argv[1:4]))
