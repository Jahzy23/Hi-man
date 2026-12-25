"""Training, media-level evaluation and calibration."""

from __future__ import annotations

import json
from collections import defaultdict
from pathlib import Path

import numpy as np
import torch
from torch import nn
from torch.utils.data import DataLoader

from .dataset import Crop, EvalSet, TrainSet, dataset_kind, load_index
from .model import Classifier, load_checkpoint, save_checkpoint
from .scoring import Calibration, fit_calibration, media_logit, roc_auc


@torch.inference_mode()
def _crop_logits(model: Classifier, data: EvalSet, device: torch.device, batch: int, workers: int) -> np.ndarray:
    model.eval()
    loader = DataLoader(data, batch, num_workers=workers)
    return np.concatenate([model(x.to(device)).float().cpu().numpy() for x in loader])


def _by_media(crops: list[Crop], logits: np.ndarray) -> list[float]:
    media: dict[str, dict[int, list[float]]] = defaultdict(lambda: defaultdict(list))
    for crop, logit in zip(crops, logits):
        media[crop.media][crop.track].append(float(logit))
    return [media_logit([np.array(t) for t in tracks.values()])[0] for tracks in media.values()]


def score_split(model: Classifier, crops: list[Crop], device: torch.device, batch: int, workers: int,
                allow_blended: bool) -> tuple[np.ndarray, np.ndarray, str]:
    """Media logits and labels; without labelled fakes, blended reals stand in."""
    real = [c for c in crops if c.label == 0]
    fake = [c for c in crops if c.label == 1]
    if not real:
        raise ValueError("this split has no real media")
    source = "labelled"
    if not fake:
        if not allow_blended:
            raise ValueError("this split has no labelled fake media, so accuracy cannot be measured")
        fake, source = real, "self_blended"
    real_scores = _by_media(real, _crop_logits(model, EvalSet(real), device, batch, workers))
    fake_scores = _by_media(fake, _crop_logits(model, EvalSet(fake, source == "self_blended"), device, batch, workers))
    return (np.array(real_scores + fake_scores),
            np.array([0] * len(real_scores) + [1] * len(fake_scores)), source)


def train(data: Path, out: Path, *, backbone: str, pretrained: bool, epochs: int, samples: int, batch: int, lr: float,
          blend_share: float, max_error: float, workers: int, device: torch.device, seed: int) -> dict:
    torch.manual_seed(seed)
    kind = dataset_kind(data)
    train_set = TrainSet(load_index(data, "train"), samples, blend_share, seed)
    val_crops = load_index(data, "val")
    if not any(c.label == 0 for c in val_crops):
        raise ValueError("the validation split has no real media")
    model = Classifier(backbone, pretrained).to(device)
    optimizer = torch.optim.AdamW(model.parameters(), lr=lr, weight_decay=0.02)
    steps = epochs * (samples // batch)
    if steps < 1:
        raise ValueError("--samples must be at least --batch")
    schedule = torch.optim.lr_scheduler.OneCycleLR(optimizer, lr, total_steps=steps, pct_start=0.1)
    loss_function = nn.BCEWithLogitsLoss()
    amp = device.type == "cuda"
    scaler = torch.amp.GradScaler(enabled=amp)
    out.mkdir(parents=True, exist_ok=True)

    best: dict | None = None
    with (out / "log.jsonl").open("w", encoding="utf-8") as log:
        for epoch in range(epochs):
            train_set.epoch = epoch  # workers are recreated per epoch and see this value
            loader = DataLoader(train_set, batch, shuffle=True, num_workers=workers, drop_last=True, pin_memory=amp)
            model.train()
            total = 0.0
            for x, y in loader:
                with torch.autocast(device.type, enabled=amp):
                    loss = loss_function(model(x.to(device, non_blocking=True)), y.to(device, non_blocking=True))
                if not torch.isfinite(loss):
                    raise RuntimeError(f"loss became non-finite in epoch {epoch + 1}; lower --lr")
                optimizer.zero_grad(set_to_none=True)
                scaler.scale(loss).backward()
                scaler.step(optimizer)
                scaler.update()
                schedule.step()
                total += loss.item()
            logits, labels, source = score_split(model, val_crops, device, batch, workers,
                                                 allow_blended=kind == "face")
            row = {"epoch": epoch + 1, "train_loss": total / len(loader),
                   "val_auc": roc_auc(logits, labels), "val_fakes": source}
            print(json.dumps(row), flush=True)
            log.write(json.dumps(row) + "\n")
            log.flush()
            if best is None or row["val_auc"] > best["val_auc"]:
                try:
                    calibration = fit_calibration(logits, labels, source, max_error)
                except ValueError as error:
                    print(f"epoch {epoch + 1} not saved: {error}", flush=True)
                    continue
                best = row
                save_checkpoint(out / "model.pt", model, kind, calibration, {**row, "pretrained": pretrained, "seed": seed})
    if best is None:
        raise RuntimeError("no epoch produced a usable model")
    return best


def evaluate(checkpoint: Path, data: Path, split: str, batch: int, workers: int, device: torch.device) -> dict:
    model, kind, calibration = load_checkpoint(checkpoint, device)
    if kind != dataset_kind(data):
        raise ValueError(f"the model checks {kind!r} but the dataset was prepared for {dataset_kind(data)!r}")
    logits, labels, _ = score_split(model, load_index(data, split), device, batch, workers, allow_blended=False)
    return {"kind": kind, "split": split, **verdict_report(logits, labels, calibration)}


def verdict_report(logits: np.ndarray, labels: np.ndarray, calibration: Calibration) -> dict:
    probability = np.array([calibration.probability(x) for x in logits])
    verdicts = np.array([calibration.verdict(p) for p in probability])
    report: dict = {"auc": roc_auc(logits, labels), "brier": float(np.mean((probability - labels) ** 2))}
    for name, label in (("real", 0), ("fake", 1)):
        mine = verdicts[labels == label]
        report[name] = {"count": len(mine), **{v: int((mine == v).sum())
                                               for v in ("likely_real", "inconclusive", "likely_fake")}}
    return report
