"""Command line: prepare, train, evaluate, detect."""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path


def _positive_int(text: str) -> int:
    value = int(text)
    if value < 1:
        raise argparse.ArgumentTypeError("must be at least 1")
    return value


def _positive(text: str) -> float:
    value = float(text)
    if not 0 < value < float("inf"):
        raise argparse.ArgumentTypeError("must be a positive number")
    return value


def _share(text: str) -> float:
    value = float(text)
    if not 0 <= value <= 1:
        raise argparse.ArgumentTypeError("must be between 0 and 1")
    return value


def _error_rate(text: str) -> float:
    value = float(text)
    if not 0 <= value < 0.5:
        raise argparse.ArgumentTypeError("must be at least 0 and below 0.5")
    return value


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="dfdetect", description="Deepfake detection for images and video.")
    commands = parser.add_subparsers(dest="command", required=True)
    cores = os.cpu_count() or 1

    sampling = argparse.ArgumentParser(add_help=False)
    sampling.add_argument("--fps", type=_positive, default=4.0, help="frames sampled per second of video")
    sampling.add_argument("--max-frames", type=_positive_int, default=64, help="frame limit per video, spread over its length")
    compute = argparse.ArgumentParser(add_help=False)
    compute.add_argument("--device", default="auto", help="auto, cpu, cuda, cuda:1, mps")
    compute.add_argument("--batch", type=_positive_int, default=32)

    p = commands.add_parser("prepare", parents=[sampling], help="extract training crops from a labelled manifest")
    p.add_argument("--kind", choices=["face", "generated"], default="face",
                   help="face: manipulated faces; generated: fully AI-generated pictures")
    p.add_argument("manifest", type=Path, help="CSV with path,label,group[,split]")
    p.add_argument("out", type=Path)
    p.add_argument("--workers", type=_positive_int, default=cores)

    p = commands.add_parser("train", parents=[compute], help="train and calibrate a model")
    p.add_argument("data", type=Path, help="folder written by prepare")
    p.add_argument("out", type=Path, help="run folder; receives model.pt and log.jsonl")
    p.add_argument("--backbone", default="tf_efficientnet_b4.ns_jft_in1k", help="any timm image model")
    p.add_argument("--no-pretrained", action="store_true", help="start from random weights (no Hugging Face download)")
    p.add_argument("--epochs", type=_positive_int, default=20)
    p.add_argument("--samples", type=_positive_int, default=16000, help="crops drawn per epoch")
    p.add_argument("--lr", type=_positive, default=3e-4)
    p.add_argument("--blend-share", type=_share, default=0.5,
                   help="face data only: share of fakes that are self-blended; always 1 without labelled fakes")
    p.add_argument("--max-error", type=_error_rate, default=0.05, help="target error rate per class for the verdict thresholds")
    p.add_argument("--workers", type=int, default=cores)
    p.add_argument("--seed", type=int, default=0)

    p = commands.add_parser("evaluate", parents=[compute], help="measure a model on labelled media")
    p.add_argument("model", type=Path)
    p.add_argument("data", type=Path)
    p.add_argument("--split", choices=["val", "test"], default="test")
    p.add_argument("--workers", type=int, default=cores)

    p = commands.add_parser("detect", parents=[sampling, compute], help="analyse images or videos, one JSON object per line")
    p.add_argument("model", type=Path)
    p.add_argument("media", type=Path, nargs="+")
    p.add_argument("--also", type=Path, metavar="MODEL", help="second model, for the other kind of fake")
    return parser


def run(args: argparse.Namespace) -> int:
    if args.command == "prepare":
        from .dataset import prepare

        report = prepare(args.manifest, args.out, args.kind, args.fps, args.max_frames, args.workers)
        print(json.dumps(report, indent=2))
        return 0

    from .model import pick_device

    device = pick_device(args.device)
    if args.command == "train":
        from .train import train

        best = train(args.data, args.out, backbone=args.backbone, pretrained=not args.no_pretrained, epochs=args.epochs,
                     samples=args.samples, batch=args.batch, lr=args.lr, blend_share=args.blend_share,
                     max_error=args.max_error, workers=args.workers, device=device, seed=args.seed)
        print(json.dumps({"saved": str(args.out / "model.pt"), "best": best}))
        return 0
    if args.command == "evaluate":
        from .train import evaluate

        print(json.dumps(evaluate(args.model, args.data, args.split, args.batch, args.workers, device), indent=2))
        return 0

    from .detect import Detector
    from .faces import MediaError

    detector = Detector([args.model] + ([args.also] if args.also else []), device, args.batch)
    failed = False
    for path in args.media:
        try:
            result = detector.analyse(path, args.fps, args.max_frames)
        except (MediaError, OSError) as error:
            result, failed = {"file": str(path), "verdict": "error", "error": str(error)}, True
        print(json.dumps(result), flush=True)
    return 1 if failed else 0


def main() -> None:
    args = build_parser().parse_args()
    try:
        code = run(args)
    except (ValueError, OSError, RuntimeError) as error:
        print(f"error: {error}", file=sys.stderr)
        code = 1
    sys.exit(code)
