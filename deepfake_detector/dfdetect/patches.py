"""Native-resolution patches for whole-picture checks.

Generators leave their traces in fine pixel statistics, which resizing wipes
out, so pictures are cut into patches and never scaled.
"""

from __future__ import annotations

from pathlib import Path

import cv2
import numpy as np

from .faces import CROP_SIZE, IMAGE_SUFFIXES, Face, Track, read_frames

MIN_SIDE = 128  # smaller pictures hold too little evidence
GRID = 3  # at most GRID x GRID patches per still picture


def _starts(length: int) -> list[int]:
    count = min(GRID, max(1, round(length / CROP_SIZE)))
    if count == 1:
        return [(length - CROP_SIZE) // 2]
    return [round(v) for v in np.linspace(0, length - CROP_SIZE, count)]


def cut_patches(frame: np.ndarray, time: float) -> list[Face]:
    height, width = frame.shape[:2]
    if min(height, width) < MIN_SIDE:
        return []
    padded = cv2.copyMakeBorder(frame, 0, max(0, CROP_SIZE - height), 0, max(0, CROP_SIZE - width), cv2.BORDER_REFLECT_101)
    return [
        Face(time, (x, y, min(CROP_SIZE, width), min(CROP_SIZE, height)), None,
             padded[y : y + CROP_SIZE, x : x + CROP_SIZE].copy())
        for y in _starts(padded.shape[0]) for x in _starts(padded.shape[1])
    ]


def extract_patches(path: Path, fps: float = 4.0, max_frames: int = 64) -> list[Track]:
    """All patches of the file as one track, or no track if it is too small.

    A still contributes its whole grid; each video frame contributes one patch,
    walking over the grid from frame to frame.
    """
    still = path.suffix.lower() in IMAGE_SUFFIXES
    found: list[Face] = []
    for k, (time, frame) in enumerate(read_frames(path, fps, max_frames)):
        patches = cut_patches(frame, time)
        found += patches if still or not patches else [patches[k % len(patches)]]
    return [Track(found)] if found else []
