"""Inference on a media file."""

from __future__ import annotations

from pathlib import Path

import numpy as np
import torch

from .dataset import to_tensor
from .faces import FaceDetector, extract_tracks
from .model import load_checkpoint
from .scoring import media_logit


class Detector:
    def __init__(self, checkpoint: Path, device: torch.device, batch: int = 32) -> None:
        self.model, self.calibration, self.info = load_checkpoint(checkpoint, device)
        self.faces = FaceDetector()
        self.device, self.batch = device, batch

    @torch.inference_mode()
    def _logits(self, crops: list[np.ndarray]) -> np.ndarray:
        parts = [
            self.model(torch.stack([to_tensor(c) for c in crops[i : i + self.batch]]).to(self.device))
            for i in range(0, len(crops), self.batch)
        ]
        return torch.cat(parts).float().cpu().numpy()

    def analyse(self, path: Path, fps: float = 4.0, max_frames: int = 64) -> dict:
        tracks = extract_tracks(path, self.faces, fps, max_frames)
        if not tracks:
            return {"file": str(path), "verdict": "no_face", "fake_probability": None, "tracks": []}
        flat = self._logits([f.crop for t in tracks for f in t.faces])
        ends = np.cumsum([len(t.faces) for t in tracks])
        per_track = np.split(flat, ends[:-1])
        logit, decisive = media_logit(per_track)
        probability = self.calibration.probability(logit)
        result = {
            "file": str(path),
            "verdict": self.calibration.verdict(probability),
            "fake_probability": round(probability, 4),
            "decisive_track": decisive,
            "tracks": [
                {
                    "fake_probability": round(self.calibration.probability(float(scores.mean())), 4),
                    "faces": [
                        {"time": round(f.time, 3), "box": [round(v) for v in f.box],
                         "fake_probability": round(self.calibration.probability(float(s)), 4)}
                        for f, s in zip(track.faces, scores)
                    ],
                }
                for track, scores in zip(tracks, per_track)
            ],
        }
        if self.calibration.source != "labelled":
            result["warning"] = "calibrated on self-blended pseudo-fakes only; probabilities are not validated on real deepfakes"
        return result
