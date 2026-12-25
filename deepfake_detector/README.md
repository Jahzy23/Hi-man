# dfdetect

Detects manipulated faces (face swaps, reenactment, blended edits) in images and
video. It finds and tracks every face, scores each one with a neural classifier,
and returns `likely_fake`, `likely_real`, `inconclusive` or `no_face` as JSON.

**No trained model is included.** `detect` needs a `model.pt` that you produce
with `train`. The small benchmark below shows what to expect from a quick run.

## Install

Python 3.11 or newer. For an NVIDIA GPU on Windows, install the CUDA build of
PyTorch first, using the command from pytorch.org.

    python -m venv .venv
    .venv\Scripts\activate          (Linux/macOS: source .venv/bin/activate)
    pip install -e .

## Use

1. Describe your media in a CSV. Paths are relative to the CSV file.

       path,label,group,split
       real/anna_01.mp4,real,anna,
       real/ben_01.mp4,real,ben,
       fake/anna_as_ben.mp4,fake,anna;ben,

   `group` is the person or source clip; a swap lists both people. Everything
   linked by a shared group goes to the same split, so the model cannot score
   well by recognising people. If many swaps link everybody together, nearly all
   media ends up in one split: fill in `split` (`train`, `val`, `test`) yourself,
   as the FaceForensics++ official split does.

   Real and fake files must have the same kind of resolution and compression.
   Otherwise the model learns the file format instead of the manipulation, and
   the test score looks far better than it is. Re-encode both classes the same
   way when their origins differ.

2. Extract faces, train, measure:

       dfdetect prepare media.csv data/set1
       dfdetect train data/set1 runs/first
       dfdetect evaluate runs/first/model.pt data/set1

   Training downloads ImageNet weights from Hugging Face; `--no-pretrained`
   avoids that at a large cost in accuracy. If the download hangs behind a proxy,
   set `HF_HUB_DISABLE_XET=1`. Use a GPU for real runs.

3. Check files:

       dfdetect detect runs/first/model.pt clip.mp4 photo.jpg

## How it works

- **Faces:** YuNet detector, up to 64 frames per video at 4 fps. Faces are linked
  into tracks by position, and the most suspicious track decides the verdict.
- **Training fakes:** half are your labelled fakes, half are real faces blended
  onto altered copies of themselves ("self-blended images", CVPR 2022). The
  second kind teaches blending traces, not one generator's fingerprint, and
  makes training possible with real footage only.
- **Verdict:** scores are calibrated on the validation split. The thresholds aim
  for at most 5 % errors per class there (`--max-error`); anything between them
  is `inconclusive`.

## Benchmark

A small CPU run, not a tuned model: ResNet-18, 6 epochs of 1,600 faces, still
images only. Data: a 1,500-pair subset of DeepFakeFace (InsightFace swaps against
IMDB-WIKI photos), with both classes resized to at most 400 pixels and saved as
JPEG quality 80. No identity is shared between splits. AUC 0.5 is guessing, 1.0
is perfect.

| Training fakes | InsightFace swaps, 192 fake / 159 real | Stable Diffusion inpainting, 179 / 159 |
|---|---|---|
| Labelled swaps + self-blended | AUC 0.874 | AUC 0.721 |
| Self-blended only | AUC 0.730 | AUC 0.580 |

Neither model saw inpainted fakes in training. Both used labelled swaps in
validation to pick the epoch and the thresholds. With most of the face covered,
the first model still reaches 0.63 on the swaps, so part of its score comes from
image differences outside the face.

## Limits

- Fully generated images or video (diffusion, GAN portraits), lip-sync-only edits
  and cloned audio are not what self-blending teaches. Add labelled examples and
  measure them separately.
- Accuracy usually drops on generators, cameras and compression absent from the
  training data. Test on a dataset you did not train on before relying on it.
- With no labelled fakes in validation, `detect` adds a `warning`: its
  probabilities then only describe synthetic pseudo-fakes.
- Faces smaller than 48 pixels are skipped.
- A verdict is a lead for a human reviewer, not proof.

`dfdetect/assets/yunet.onnx` comes from ShiqiYu/libfacedetection.train (BSD
3-Clause, see `YUNET_LICENSE`).
