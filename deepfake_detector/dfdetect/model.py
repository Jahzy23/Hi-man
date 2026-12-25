"""Face-crop classifier and its checkpoint format."""

from __future__ import annotations

import pickle
from pathlib import Path

import timm
import torch
from torch import nn

from .faces import CROP_MARGIN, CROP_SIZE
from .scoring import KINDS, Calibration

FORMAT = 1


class Classifier(nn.Module):
    """timm backbone with a single fake/real logit."""

    def __init__(self, backbone: str, pretrained: bool = False) -> None:
        super().__init__()
        self.backbone_name = backbone
        self.net = timm.create_model(backbone, pretrained=pretrained, num_classes=1)
        config = self.net.pretrained_cfg
        self.register_buffer("mean", torch.tensor(config["mean"]).view(1, 3, 1, 1))
        self.register_buffer("std", torch.tensor(config["std"]).view(1, 3, 1, 1))

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        return self.net((x - self.mean) / self.std).squeeze(1)


def pick_device(name: str) -> torch.device:
    if name == "auto":
        name = "cuda" if torch.cuda.is_available() else "mps" if torch.backends.mps.is_available() else "cpu"
    return torch.device(name)


def save_checkpoint(path: Path, model: Classifier, kind: str, calibration: Calibration, info: dict) -> None:
    temporary = path.with_suffix(".tmp")
    torch.save({
        "format": FORMAT, "kind": kind, "backbone": model.backbone_name, "crop_size": CROP_SIZE, "crop_margin": CROP_MARGIN,
        "state": {k: v.cpu() for k, v in model.state_dict().items()},
        "calibration": calibration.to_dict(), "info": info,
    }, temporary)
    temporary.replace(path)


def load_checkpoint(path: Path, device: torch.device) -> tuple[Classifier, str, Calibration]:
    try:
        data = torch.load(path, map_location="cpu", weights_only=True)
    except (pickle.UnpicklingError, EOFError) as error:
        raise ValueError(f"{path} is not a dfdetect checkpoint") from error
    if not isinstance(data, dict) or data.get("format") != FORMAT:
        raise ValueError(f"{path} is not a dfdetect checkpoint")
    if (data["crop_size"], data["crop_margin"]) != (CROP_SIZE, CROP_MARGIN):
        raise ValueError(f"{path} was trained with different crop settings")
    kind = data.get("kind", "face")  # checkpoints from before the second check are face models
    if kind not in KINDS:
        raise ValueError(f"{path} is for an unknown check: {kind}")
    model = Classifier(data["backbone"])
    model.load_state_dict(data["state"])
    return model.to(device).eval(), kind, Calibration(**data["calibration"])
