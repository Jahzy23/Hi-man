"""Pure scoring logic: aggregation, calibration, thresholds and metrics.

Logits are positive for fake. Labels are 1 for fake, 0 for real.
"""

from __future__ import annotations

from dataclasses import asdict, dataclass

import numpy as np

MIN_TRACK_FACES = 3
KINDS = ("face", "generated")  # manipulated faces, fully generated pictures


def media_logit(track_logits: list[np.ndarray]) -> tuple[float, int]:
    """Score of the most suspicious track and that track's index.

    One swapped person makes the file fake, so tracks are combined with max.
    Tracks shorter than MIN_TRACK_FACES are ignored when a longer one exists.
    """
    longest = max(len(t) for t in track_logits)
    needed = min(MIN_TRACK_FACES, longest)
    means = [float(np.mean(t)) if len(t) >= needed else -np.inf for t in track_logits]
    best = int(np.argmax(means))
    return means[best], best


def sigmoid(x):
    return 1 / (1 + np.exp(-np.clip(x, -60, 60)))


@dataclass
class Calibration:
    """Maps a raw media logit to a probability and a verdict."""

    scale: float
    bias: float
    real_below: float  # probability thresholds; between them the verdict is inconclusive
    fake_above: float
    source: str  # "labelled" or "self_blended": what the validation fakes were
    positives: int
    negatives: int

    def probability(self, logit: float) -> float:
        return float(sigmoid(self.scale * logit + self.bias))

    def verdict(self, probability: float) -> str:
        if probability > self.fake_above:
            return "likely_fake"
        if probability < self.real_below:
            return "likely_real"
        return "inconclusive"

    def to_dict(self) -> dict:
        return asdict(self)


def fit_calibration(logits: np.ndarray, labels: np.ndarray, source: str, max_error: float) -> Calibration:
    """Platt scaling, then thresholds holding each error rate near max_error."""
    logits, labels = np.asarray(logits, np.float64), np.asarray(labels)
    positives, negatives = int((labels == 1).sum()), int((labels == 0).sum())
    if not positives or not negatives:
        raise ValueError("calibration needs both real and fake validation media")
    if roc_auc(logits, labels) <= 0.5:
        raise ValueError("the model does not separate validation fakes from reals")

    # Platt's smoothed targets keep the fit finite on separable data.
    target = np.where(labels == 1, (positives + 1) / (positives + 2), 1 / (negatives + 2))
    spread = max(float(logits.std()), 1e-6)
    centre = float(logits.mean())
    x = np.stack([(logits - centre) / spread, np.ones_like(logits)], 1)
    w = np.zeros(2)

    def loss(weights: np.ndarray) -> float:
        z = x @ weights
        return float(np.mean(np.logaddexp(0, z) - target * z)) + 5e-7 * float(weights @ weights)

    for _ in range(100):
        p = sigmoid(x @ w)
        gradient = x.T @ (p - target) / len(x) + 1e-6 * w
        hessian = (x * (p * (1 - p))[:, None]).T @ x / len(x) + 1e-6 * np.eye(2)
        step = np.linalg.solve(hessian, gradient)
        rate = 1.0
        while rate > 1e-6 and loss(w - rate * step) > loss(w):
            rate /= 2
        w = w - rate * step
        if np.abs(rate * step).max() < 1e-9:
            break
    scale, bias = float(w[0] / spread), float(w[1] - w[0] * centre / spread)
    if scale <= 0:
        raise ValueError("validation fakes do not score above validation reals on average")

    probability = sigmoid(scale * logits + bias)
    fake_above = float(np.quantile(probability[labels == 0], 1 - max_error, method="higher"))
    real_below = float(np.quantile(probability[labels == 1], max_error, method="lower"))
    if real_below > fake_above:  # classes separate: any cut between them satisfies both limits
        real_below = fake_above = (real_below + fake_above) / 2
    return Calibration(scale, bias, real_below, fake_above, source, positives, negatives)


def combine_verdicts(verdicts: list[str]) -> str:
    """One verdict from several checks.

    Any fake finding decides. `no_face` says nothing about the picture itself,
    so another check may still clear the file.
    """
    if len(verdicts) == 1:
        return verdicts[0]
    if "likely_fake" in verdicts:
        return "likely_fake"
    informative = [v for v in verdicts if v != "no_face"]
    if informative and all(v == "likely_real" for v in informative):
        return "likely_real"
    return "inconclusive"


def roc_auc(scores: np.ndarray, labels: np.ndarray) -> float:
    """Probability that a random fake outscores a random real; ties count half."""
    scores, labels = np.asarray(scores), np.asarray(labels)
    fake, real = scores[labels == 1], np.sort(scores[labels == 0])
    if not len(fake) or not len(real):
        return float("nan")
    below = np.searchsorted(real, fake, "left")
    not_above = np.searchsorted(real, fake, "right")
    return float((below + not_above).sum() / 2 / (len(fake) * len(real)))
