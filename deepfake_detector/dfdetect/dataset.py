"""Manifest handling, face-crop extraction and the training dataset."""

from __future__ import annotations

import csv
import hashlib
import json
from collections import defaultdict
from concurrent.futures import ProcessPoolExecutor
from dataclasses import dataclass
from pathlib import Path

import cv2
import numpy as np
import torch
from torch.utils.data import Dataset

from .faces import CROP_SIZE, FaceDetector, MediaError, extract_tracks
from .patches import extract_patches
from .scoring import KINDS
from .synth import degrade, self_blend

SPLITS = ("train", "val", "test")
LABELS = {"real": 0, "fake": 1}
INDEX_FIELDS = ["file", "media", "label", "split", "track", "landmarks"]


@dataclass
class Media:
    path: Path
    label: int
    groups: list[str]
    split: str


def read_manifest(manifest: Path) -> list[Media]:
    """Read path,label,group[,split]; relative paths are relative to the manifest.

    A group is a person or source clip; a face swap lists both people as "a;b".
    Media connected through any shared group always land in the same split, or
    the model could score well by recognising people.
    """
    with manifest.open(newline="", encoding="utf-8-sig") as f:
        reader = csv.DictReader(f)
        missing = {"path", "label", "group"} - set(reader.fieldnames or [])
        if missing:
            raise ValueError(f"{manifest}: missing column(s) {', '.join(sorted(missing))}")
        rows = list(reader)
    items: list[Media] = []
    seen: set[Path] = set()
    for line, row in enumerate(rows, 2):
        label, split = (row["label"] or "").strip().lower(), (row.get("split") or "").strip().lower()
        groups = [g.strip() for g in (row["group"] or "").split(";") if g.strip()]
        path = (manifest.parent / (row["path"] or "")).resolve()
        if label not in LABELS:
            raise ValueError(f"{manifest}:{line}: label must be real or fake, got {label!r}")
        if not groups:
            raise ValueError(f"{manifest}:{line}: group is empty")
        if split and split not in SPLITS:
            raise ValueError(f"{manifest}:{line}: split must be one of {', '.join(SPLITS)}")
        if not path.is_file():
            raise ValueError(f"{manifest}:{line}: no such file: {path}")
        if path in seen:
            raise ValueError(f"{manifest}:{line}: duplicate path: {path}")
        seen.add(path)
        items.append(Media(path, LABELS[label], groups, split))
    if not items:
        raise ValueError(f"{manifest}: no rows")
    _assign_splits(items)
    return items


def _assign_splits(items: list[Media]) -> None:
    parent: dict[str, str] = {}

    def find(g: str) -> str:
        parent.setdefault(g, g)
        while parent[g] != g:
            parent[g] = parent[parent[g]]
            g = parent[g]
        return g

    for item in items:
        for g in item.groups[1:]:
            parent[find(g)] = find(item.groups[0])
    clusters: dict[str, list[Media]] = defaultdict(list)
    for item in items:
        clusters[find(item.groups[0])].append(item)

    free = []
    counts = dict.fromkeys(SPLITS, 0)
    for members in clusters.values():
        fixed = {m.split for m in members if m.split}
        if len(fixed) > 1:
            names = sorted({g for m in members for g in m.groups})[:5]
            raise ValueError(f"linked groups {names} are in more than one split: {sorted(fixed)}")
        if fixed:
            split = fixed.pop()
            for m in members:
                m.split = split
            counts[split] += len(members)
        else:
            free.append(members)

    # Fill the split that is furthest below its share, biggest clusters first.
    share = {"train": 0.7, "val": 0.15, "test": 0.15}
    free.sort(key=lambda c: (-len(c), hashlib.sha256(min(c[0].groups).encode()).hexdigest()))
    for members in free:
        split = max(SPLITS, key=lambda s: share[s] * len(items) - counts[s])
        for m in members:
            m.split = split
        counts[split] += len(members)


_detector: FaceDetector | None = None


def _init_worker() -> None:
    global _detector
    cv2.setNumThreads(1)
    _detector = FaceDetector()


def _extract_one(job: tuple[Media, Path, str, float, int]) -> tuple[list[dict], str | None]:
    item, out, kind, fps, max_frames = job
    try:
        if kind == "face":
            tracks = extract_tracks(item.path, _detector, fps, max_frames)
        else:
            tracks = extract_patches(item.path, fps, max_frames)
    except MediaError as error:
        return [], str(error)
    if not tracks:
        return [], f"{'no face found' if kind == 'face' else 'picture too small'}: {item.path}"
    if item.split != "test" and item.label == 1:
        # Which person was swapped is unknown; keep only the dominant face so
        # that untouched bystanders are not taught as fake.
        tracks = tracks[:1]
    name = f"{item.path.stem[:40]}-{hashlib.sha256(str(item.path).encode()).hexdigest()[:10]}"
    folder = out / "crops" / name
    folder.mkdir(parents=True, exist_ok=True)
    rows = []
    for t, track in enumerate(tracks):
        for i, face in enumerate(track.faces):
            file = folder / f"{t:02d}_{i:03d}.png"
            encoded = cv2.imencode(".png", face.crop)[1]
            file.write_bytes(encoded.tobytes())
            rows.append({
                "file": file.relative_to(out).as_posix(), "media": name, "label": item.label, "split": item.split,
                "track": t, "landmarks": "" if face.landmarks is None else " ".join(f"{v:.2f}" for v in face.landmarks.ravel()),
            })
    return rows, None


def prepare(manifest: Path, out: Path, kind: str, fps: float, max_frames: int, workers: int) -> dict:
    items = read_manifest(manifest)
    if (out / "index.csv").exists():
        raise ValueError(f"{out} already holds a prepared dataset; choose another folder")
    out.mkdir(parents=True, exist_ok=True)
    (out / "dataset.json").write_text(json.dumps({"kind": kind}), encoding="utf-8")
    rows, skipped = [], []
    with ProcessPoolExecutor(workers, initializer=_init_worker) as pool:
        for found, problem in pool.map(_extract_one, [(i, out, kind, fps, max_frames) for i in items]):
            rows += found
            if problem:
                skipped.append(problem)
    with (out / "index.csv").open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, INDEX_FIELDS)
        writer.writeheader()
        writer.writerows(rows)
    media = {(r["media"], r["split"], r["label"]) for r in rows}
    counts = {s: {n: sum(m[1:] == (s, v) for m in media) for n, v in LABELS.items()} for s in SPLITS}
    return {"kind": kind, "media": counts, "crops": len(rows), "skipped": skipped}


@dataclass
class Crop:
    file: Path
    media: str
    label: int
    track: int
    landmarks: np.ndarray | None


def dataset_kind(data: Path) -> str:
    file = data / "dataset.json"
    kind = json.loads(file.read_text(encoding="utf-8"))["kind"] if file.exists() else "face"
    if kind not in KINDS:
        raise ValueError(f"{file}: unknown kind {kind!r}")
    return kind


def load_index(data: Path, split: str) -> list[Crop]:
    with (data / "index.csv").open(newline="", encoding="utf-8") as f:
        return [
            Crop(data / r["file"], r["media"], int(r["label"]), int(r["track"]),
                 np.array(r["landmarks"].split(), np.float32).reshape(5, 2) if r["landmarks"] else None)
            for r in csv.DictReader(f)
            if r["split"] == split
        ]


def to_tensor(crop: np.ndarray) -> torch.Tensor:
    """BGR uint8 HWC to RGB float CHW in [0, 1]; the model normalises."""
    return torch.from_numpy(crop[:, :, ::-1].copy()).permute(2, 0, 1).float() / 255


def _read(crop: Crop) -> np.ndarray:
    image = cv2.imdecode(np.frombuffer(crop.file.read_bytes(), np.uint8), cv2.IMREAD_COLOR)
    if image is None or image.shape != (CROP_SIZE, CROP_SIZE, 3):
        raise ValueError(f"damaged crop: {crop.file}")
    return image


class TrainSet(Dataset):
    """One epoch draws `length` samples: half real, half fake.

    Fakes are self-blended reals with probability `blend_share`, otherwise
    labelled fakes. Sampling picks the media first, so long clips do not
    dominate.
    """

    def __init__(self, crops: list[Crop], length: int, blend_share: float, seed: int) -> None:
        self.by_media: dict[int, list[list[Crop]]] = {}
        for label in (0, 1):
            media: dict[str, list[Crop]] = defaultdict(list)
            for c in crops:
                if c.label == label:
                    media[c.media].append(c)
            self.by_media[label] = list(media.values())
        if not self.by_media[0]:
            raise ValueError("the training split has no real media")
        if crops[0].landmarks is None:  # blending imitates face edits only
            blend_share = 0.0
            if not self.by_media[1]:
                raise ValueError("training on generated pictures needs labelled fakes")
        self.blend_share = blend_share if self.by_media[1] else 1.0
        self.length, self.seed, self.epoch = length, seed, 0

    def __len__(self) -> int:
        return self.length

    def __getitem__(self, i: int) -> tuple[torch.Tensor, torch.Tensor]:
        rng = np.random.default_rng((self.seed, self.epoch, i))
        label = i % 2
        blend = label == 1 and rng.random() < self.blend_share
        pool = self.by_media[0 if blend else label]
        clip = pool[rng.integers(len(pool))]
        crop = clip[rng.integers(len(clip))]
        image = _read(crop)
        if blend:
            image = self_blend(image, crop.landmarks, rng)
        return to_tensor(degrade(image, rng)), torch.tensor(float(label))


class EvalSet(Dataset):
    """Every crop of a split in order; `blend` turns each into a fixed pseudo-fake."""

    def __init__(self, crops: list[Crop], blend: bool = False) -> None:
        self.crops, self.blend = crops, blend

    def __len__(self) -> int:
        return len(self.crops)

    def __getitem__(self, i: int) -> torch.Tensor:
        crop = self.crops[i]
        image = _read(crop)
        if self.blend:
            # One seed per track: a real swap has consistent parameters over time.
            seed = int(hashlib.sha256(f"{crop.media}/{crop.track}".encode()).hexdigest()[:8], 16)
            image = self_blend(image, crop.landmarks, np.random.default_rng(seed))
        return to_tensor(image)
