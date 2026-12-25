"""Fixed-scale patches for whole-picture checks.

Every picture is scaled so that its short side equals the patch size. Picture
size therefore cannot give a label away in training, and a model meets the same
scale in use that it was trained on. The price is the finest pixel detail.
"""

from __future__ import annotations

from pathlib import Path

import cv2
import numpy as np

from .faces import CROP_SIZE, IMAGE_SUFFIXES, Face, Track, read_frames

MIN_SIDE = 128  # smaller pictures hold too little evidence
MAX_PATCHES = 3  # per picture, spread along the long side


def cut_patches(frame: np.ndarray, time: float) -> list[Face]:
    height, width = frame.shape[:2]
    short = min(height, width)
    if short < MIN_SIDE:
        return []
    scale = CROP_SIZE / short
    size = (max(CROP_SIZE, round(width * scale)), max(CROP_SIZE, round(height * scale)))
    small = cv2.resize(frame, size, interpolation=cv2.INTER_AREA if scale < 1 else cv2.INTER_LINEAR)
    spare = max(size) - CROP_SIZE
    count = min(MAX_PATCHES, max(1, round(max(size) / CROP_SIZE)))
    offsets = [spare // 2] if count == 1 else [round(v) for v in np.linspace(0, spare, count)]
    patches = []
    for offset in offsets:
        x, y = (offset, 0) if width >= height else (0, offset)
        patches.append(Face(time, (x / scale, y / scale, short, short), None,
                            small[y : y + CROP_SIZE, x : x + CROP_SIZE].copy()))
    return patches


def extract_patches(path: Path, fps: float = 4.0, max_frames: int = 64) -> list[Track]:
    """All patches of the file as one track, or no track if it is too small.

    A still contributes all its patches; each video frame contributes one,
    moving along the picture from frame to frame.
    """
    still = path.suffix.lower() in IMAGE_SUFFIXES
    found: list[Face] = []
    for k, (time, frame) in enumerate(read_frames(path, fps, max_frames)):
        patches = cut_patches(frame, time)
        found += patches if still or not patches else [patches[k % len(patches)]]
    return [Track(found)] if found else []
