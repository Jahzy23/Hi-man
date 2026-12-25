# dfdetect

Checks images and videos for two kinds of fake, each with its own model:

| Kind | Looks for | Looks at |
|---|---|---|
| `face` | face swaps, reenactment, blended face edits | every face, tracked through the video |
| `generated` | pictures made entirely by an AI generator | the whole picture, scaled to one fixed working size |

`detect` runs one or both and returns one combined verdict as JSON.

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

   For fully generated pictures, use a second manifest and `--kind generated`.
   Labelled fakes are required here. Use the prompt or source photo as `group`:

       dfdetect prepare pictures.csv data/gen1 --kind generated
       dfdetect train data/gen1 runs/gen

3. Check files, with one model or both:

       dfdetect detect runs/first/model.pt --also runs/gen/model.pt clip.mp4 photo.jpg

   Each line has a combined `verdict`, the result of each check under `checks`,
   and `not_checked` for a kind of fake no model was given for. The combined
   verdict is `likely_fake` if either check says so and `likely_real` only if
   nothing disagrees. Two checks also mean two chances of a false alarm.

## How it works

- **Faces:** YuNet detector, up to 64 frames per video at 4 fps. Faces are linked
  into tracks by position, and the most suspicious track decides the verdict.
- **Generated pictures:** each picture is scaled to a 256-pixel short side and cut
  into up to 3 patches, or one per sampled video frame; their scores are averaged.
- **Training fakes (face model):** half are your labelled fakes, half are real faces blended
  onto altered copies of themselves ("self-blended images", CVPR 2022). The
  second kind teaches blending traces, not one generator's fingerprint, and
  makes training possible with real footage only.
- **Verdict:** scores are calibrated on the validation split. The thresholds aim
  for at most 5 % errors per class there (`--max-error`); anything between them
  is `inconclusive`.

## Benchmark: manipulated faces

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

On the same test photos in their original size and format, the first model scores
AUC 0.869 on the swaps.

## Benchmark: generated pictures

Also ResNet-18 on a CPU: 6 epochs of 2,400 crops. Trained on 601 COCO photos and
1,803 pictures from Stable Diffusion 2.1, SDXL and DALL-E 3 (Defactify dataset),
tested on original files with captions not used in training.

| Test fakes | AUC | Fakes flagged | Photos wrongly flagged |
|---|---|---|---|
| Generators seen in training | 0.984 | 692 of 759 | 12 of 253 |
| Stable Diffusion 3, unseen | 0.898 | 138 of 253 | the same 12 |
| Midjourney v6, unseen | 0.891 | 153 of 253 | the same 12 |
| Stable Diffusion 1.5 portraits against IMDB-WIKI photos, unseen | 0.873 | 180 of 250 | 39 of 250 |

With every picture brought to one size and JPEG quality first, the AUCs are
0.980, 0.878, 0.879 and 0.860, so file format explains little of the score.
False alarms triple on photos from another source (last row). Add real photos
like the ones you will check to the training data.

## Limits

- Sound is not analysed, so cloned voices go unnoticed. Lip-sync-only edits need
  labelled examples in the face training data.
- Accuracy usually drops on generators, cameras and compression absent from the
  training data. Test on a dataset you did not train on before relying on it.
- With no labelled fakes in validation, `detect` adds a `warning`: its
  probabilities then only describe synthetic pseudo-fakes.
- Faces smaller than 48 pixels and pictures smaller than 128 pixels are skipped.
- A verdict is a lead for a human reviewer, not proof.

`dfdetect/assets/yunet.onnx` comes from ShiqiYu/libfacedetection.train (BSD
3-Clause, see `YUNET_LICENSE`).
