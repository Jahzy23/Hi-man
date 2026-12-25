"""Self-blended pseudo-fakes and shared image degradations.

A pseudo-fake is a real face blended onto a slightly altered copy of itself.
It carries the traces a face swap leaves (blending boundary, colour, sharpness
and geometry mismatch) without any generator-specific fingerprint. The idea is
from Shiohara & Yamasaki, "Detecting Deepfakes with Self-Blended Images",
CVPR 2022; the mask here is built from 5 landmarks instead of 81.
"""

from __future__ import annotations

import cv2
import numpy as np


def _jitter_statistics(image: np.ndarray, rng: np.random.Generator) -> np.ndarray:
    """Shift colour and sharpness by a small random amount."""
    out = image.astype(np.float32)
    out = out * rng.uniform(0.9, 1.1, 3).astype(np.float32) + rng.uniform(-12, 12, 3).astype(np.float32)
    if rng.random() < 0.5:
        blurred = cv2.GaussianBlur(out, (0, 0), rng.uniform(0.6, 1.6))
        out = blurred if rng.random() < 0.5 else out + rng.uniform(0.3, 1.0) * (out - blurred)
    else:
        size = image.shape[0]
        small = int(size * rng.uniform(0.4, 0.8))
        out = cv2.resize(cv2.resize(out, (small, small), interpolation=cv2.INTER_AREA), (size, size), interpolation=cv2.INTER_LINEAR)
    return np.clip(out, 0, 255)


def _face_mask(size: int, landmarks: np.ndarray, rng: np.random.Generator) -> np.ndarray:
    """Soft, irregular mask over the inner face, float32 in [0, 1]."""
    eyes, mouth = landmarks[:2].mean(0), landmarks[3:5].mean(0)
    down = mouth - eyes
    length = max(float(np.linalg.norm(down)), size * 0.1)
    centre = eyes + down * rng.uniform(0.4, 0.65)
    axes = (int(length * rng.uniform(0.85, 1.35)), int(length * rng.uniform(0.7, 1.1)))
    angle = float(np.degrees(np.arctan2(down[1], down[0])))
    mask = np.zeros((size, size), np.float32)
    cv2.ellipse(mask, (int(centre[0]), int(centre[1])), axes, angle, 0, 360, 1.0, -1)

    # Smooth random displacement makes the outline irregular.
    grid = rng.uniform(-1, 1, (2, 5, 5)).astype(np.float32) * size * 0.05
    dx, dy = (cv2.resize(g, (size, size), interpolation=cv2.INTER_CUBIC) for g in grid)
    ys, xs = np.mgrid[0:size, 0:size].astype(np.float32)
    mask = cv2.remap(mask, xs + dx, ys + dy, cv2.INTER_LINEAR)
    return cv2.GaussianBlur(mask, (0, 0), rng.uniform(1.0, 7.0)) * rng.choice([0.5, 0.75, 1.0, 1.0, 1.0])


def self_blend(image: np.ndarray, landmarks: np.ndarray, rng: np.random.Generator) -> np.ndarray:
    size = image.shape[0]
    inner, outer = image.astype(np.float32), image.astype(np.float32)
    if rng.random() < 0.5:
        inner = _jitter_statistics(image, rng)
    else:
        outer = _jitter_statistics(image, rng)
    matrix = cv2.getRotationMatrix2D((size / 2, size / 2), rng.uniform(-2, 2), rng.uniform(0.96, 1.04))
    matrix[:, 2] += rng.uniform(-0.03, 0.03, 2) * size
    inner = cv2.warpAffine(inner, matrix, (size, size), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REFLECT)
    mask = _face_mask(size, landmarks, rng)[..., None]
    return np.clip(inner * mask + outer * (1 - mask), 0, 255).astype(np.uint8)


def degrade(image: np.ndarray, rng: np.random.Generator) -> np.ndarray:
    """Label-independent augmentation: re-encoding, rescaling, noise, light, flip."""
    size = image.shape[0]
    if rng.random() < 0.5:
        image = image[:, ::-1].copy()
    if rng.random() < 0.3:
        small = int(size * rng.uniform(0.35, 0.9))
        image = cv2.resize(cv2.resize(image, (small, small), interpolation=cv2.INTER_AREA), (size, size), interpolation=cv2.INTER_LINEAR)
    if rng.random() < 0.3:
        light = image.astype(np.float32) * rng.uniform(0.75, 1.25) + rng.uniform(-20, 20)
        image = np.clip(light, 0, 255).astype(np.uint8)
    if rng.random() < 0.2:
        noisy = image + rng.normal(0, rng.uniform(1, 6), image.shape)
        image = np.clip(noisy, 0, 255).astype(np.uint8)
    if rng.random() < 0.6:
        _, encoded = cv2.imencode(".jpg", image, [cv2.IMWRITE_JPEG_QUALITY, int(rng.integers(35, 96))])
        image = cv2.imdecode(encoded, cv2.IMREAD_COLOR)
    return image
