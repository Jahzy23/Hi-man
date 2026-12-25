"""Media decoding, face detection, tracking and cropping.

`extract_tracks` is the only path from a media file to face crops. Dataset
preparation and inference both use it, so a model is scored on the same kind of
crop it was trained on.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path

import cv2
import numpy as np

IMAGE_SUFFIXES = {".jpg", ".jpeg", ".png", ".bmp", ".webp", ".tif", ".tiff"}
YUNET_PATH = Path(__file__).parent / "assets" / "yunet.onnx"

CROP_SIZE = 256
CROP_MARGIN = 1.4  # crop side divided by the longer side of the face box
MIN_FACE_PX = 48
MIN_CONFIDENCE = 0.7
MAX_DETECT_SIDE = 1280

# OpenCV 5 prints a harmless backend warning for every detector it creates.
cv2.utils.logging.setLogLevel(cv2.utils.logging.LOG_LEVEL_ERROR)


class MediaError(Exception):
    """The file cannot be decoded as an image or a video."""


@dataclass
class Face:
    """One analysed region: a face crop, or a picture patch from patches.py."""

    time: float  # seconds from the start of the video, 0 for images
    box: tuple[float, float, float, float]  # x, y, width, height in frame pixels
    landmarks: np.ndarray | None  # (5, 2) crop pixels: two eyes, nose, two mouth corners; None for patches
    crop: np.ndarray  # CROP_SIZE x CROP_SIZE x 3, BGR, uint8


@dataclass
class Track:
    faces: list[Face] = field(default_factory=list)


class FaceDetector:
    def __init__(self) -> None:
        self._net = cv2.FaceDetectorYN.create(str(YUNET_PATH), "", (320, 320), MIN_CONFIDENCE)

    def detect(self, frame: np.ndarray, time: float) -> list[Face]:
        height, width = frame.shape[:2]
        scale = min(1.0, MAX_DETECT_SIDE / max(height, width))
        small = frame if scale == 1.0 else cv2.resize(frame, None, fx=scale, fy=scale, interpolation=cv2.INTER_AREA)
        self._net.setInputSize((small.shape[1], small.shape[0]))
        _, rows = self._net.detect(small)
        faces = []
        for row in rows if rows is not None else []:
            if not np.isfinite(row).all():
                continue
            values = row[:14] / scale
            x, y, w, h = (float(v) for v in values[:4])
            if min(w, h) < MIN_FACE_PX:
                continue
            crop, to_crop = _crop(frame, (x, y, w, h))
            points = values[4:14].reshape(5, 2)
            landmarks = points @ to_crop[:, :2].T + to_crop[:, 2]
            faces.append(Face(time, (x, y, w, h), landmarks.astype(np.float32), crop))
        return faces


def _crop(frame: np.ndarray, box: tuple[float, float, float, float]) -> tuple[np.ndarray, np.ndarray]:
    """Square crop around the box; areas outside the frame are black."""
    x, y, w, h = box
    side = max(w, h) * CROP_MARGIN
    scale = CROP_SIZE / side
    left, top = x + w / 2 - side / 2, y + h / 2 - side / 2
    if scale < 1:
        # warpAffine does not low-pass filter, so shrink with INTER_AREA instead.
        x0, y0, n = round(left), round(top), round(side)
        fh, fw = frame.shape[:2]
        patch = np.zeros((n, n, 3), np.uint8)
        sx0, sy0, sx1, sy1 = max(x0, 0), max(y0, 0), min(x0 + n, fw), min(y0 + n, fh)
        if sx1 > sx0 and sy1 > sy0:
            patch[sy0 - y0 : sy1 - y0, sx0 - x0 : sx1 - x0] = frame[sy0:sy1, sx0:sx1]
        s = CROP_SIZE / n
        matrix = np.array([[s, 0, -x0 * s], [0, s, -y0 * s]])
        return cv2.resize(patch, (CROP_SIZE, CROP_SIZE), interpolation=cv2.INTER_AREA), matrix
    matrix = np.array([[scale, 0, -left * scale], [0, scale, -top * scale]])
    return cv2.warpAffine(frame, matrix, (CROP_SIZE, CROP_SIZE), flags=cv2.INTER_LINEAR), matrix


def read_frames(path: Path, fps: float, max_frames: int):
    """Yield (time, BGR frame), sampled evenly over the whole file."""
    if path.suffix.lower() in IMAGE_SUFFIXES:
        # imread from a buffer copes with non-ASCII Windows paths.
        frame = cv2.imdecode(np.frombuffer(path.read_bytes(), np.uint8), cv2.IMREAD_COLOR)
        if frame is None:
            raise MediaError(f"cannot decode image: {path}")
        yield 0.0, frame
        return

    capture = cv2.VideoCapture(str(path))
    try:
        if not capture.isOpened():
            raise MediaError(f"cannot open video: {path}")
        native_fps = capture.get(cv2.CAP_PROP_FPS)
        if not np.isfinite(native_fps) or not 1 <= native_fps <= 1000:
            native_fps = 25.0
        total = capture.get(cv2.CAP_PROP_FRAME_COUNT)
        step = max(1.0, native_fps / fps)
        if np.isfinite(total) and total > 0:
            step = max(step, total / max_frames)
        index, emitted = 0, 0
        while emitted < max_frames and capture.grab():
            if index >= emitted * step:
                ok, frame = capture.retrieve()
                if ok:
                    yield index / native_fps, frame
                emitted += 1
            index += 1
        if index == 0:
            raise MediaError(f"video has no decodable frames: {path}")
    finally:
        capture.release()


def _same_person(a: Face, b: Face) -> float | None:
    """Distance between two boxes in face widths, or None if they cannot match."""
    ax, ay, aw, ah = a.box
    bx, by, bw, bh = b.box
    size = max(aw, bw)
    distance = float(np.hypot(ax + aw / 2 - bx - bw / 2, ay + ah / 2 - by - bh / 2)) / size
    return distance if distance < 1.0 and 0.5 < aw / bw < 2.0 else None


def extract_tracks(path: Path, detector: FaceDetector, fps: float = 4.0, max_frames: int = 64) -> list[Track]:
    """Face tracks in the file, longest first (larger face wins a tie).

    Tracks are linked by position only: a cut or a fast move splits a person
    into several tracks, which costs evidence per track but never mixes labels
    across people standing apart.
    """
    tracks: list[Track] = []
    active: list[Track] = []
    for time, frame in read_frames(path, fps, max_frames):
        faces = detector.detect(frame, time)
        pairs = sorted(
            (distance, t, f)
            for t, track in enumerate(active)
            for f, face in enumerate(faces)
            if (distance := _same_person(track.faces[-1], face)) is not None
        )
        used_tracks, used_faces = set(), set()
        for _, t, f in pairs:
            if t not in used_tracks and f not in used_faces:
                active[t].faces.append(faces[f])
                used_tracks.add(t)
                used_faces.add(f)
        started = [Track([face]) for f, face in enumerate(faces) if f not in used_faces]
        tracks += started
        active = [active[t] for t in sorted(used_tracks)] + started
    tracks.sort(key=lambda t: (len(t.faces), np.mean([f.box[2] for f in t.faces])), reverse=True)
    return tracks
