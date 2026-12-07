"""Exports the K10 key CNN tail as one ONNX graph that takes CQT features.

The upstream model in jhurliman/jams (MIT) reads ``log1p`` of the magnitude constant-Q transform,
keeps the 192 bins between the four-semitone pads at either end of its 208-bin range, and feeds them
to a convolutional network whose head averages over time only. The constant-Q transform is a
property of the signal rather than of the weights, so the graph starts after it: the input is the
feature matrix, and the graph holds the network alone.

    python scripts/export-key-onnx.py --checkpoint key_cnn_v1.pt --output build/otter-key

The input is ``features`` [1, 1, 192, frames], one column per 4096 samples at 22050 Hz, holding
``log1p(|CQT|)`` sliced to bins [8, 200) of the 208-bin transform. The output is ``logits``
[1, 24], in the order of CLASSES with major before minor for each tonic.

The script refuses to write a model that disagrees with the reference: the features of every
reference clip come from ``librosa.cqt``, the reference logits come from the same weights applied to
those features in torch, and the export is accepted only when the graph ranks the same class first
and the soft maximum differs by at most 1e-3.
"""

import argparse
import hashlib
import sys
from pathlib import Path

import numpy as np

SR = 22050
HOP = 4096
BINS_PER_OCT = 24
PAD_SEMI = 4
N_OCT = 8
FIRST_BIN = PAD_SEMI * (BINS_PER_OCT // 12)
FEATURE_BINS = N_OCT * BINS_PER_OCT
N_BINS = FEATURE_BINS + 2 * FIRST_BIN
NOTES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
CLASSES = [f"{NOTES[c // 2]}/{'minor' if c % 2 else 'major'}" for c in range(24)]
SOFTMAX_TOLERANCE = 1e-3
# A real recording for the gate, used when this checkout happens to have the reference corpus.
FIXTURE = Path(r"D:\python\BPM-Analyzer\datasets\bpm-reference\fixtures\click_120bpm_20s.wav")


def build_cnn():
    import torch.nn as nn

    def block(cin: int, cout: int) -> list:
        return [
            nn.Conv2d(cin, cout, 3, padding=1), nn.BatchNorm2d(cout), nn.ELU(),
            nn.Conv2d(cout, cout, 3, padding=1), nn.BatchNorm2d(cout), nn.ELU(),
            nn.MaxPool2d(2),
        ]

    return nn.Sequential(
        *block(1, 16), *block(16, 32), *block(32, 64),
        nn.Dropout2d(0.2),
        # The upstream head pools over time only, keeping the frequency position of each key.
        nn.AdaptiveAvgPool2d((24, 1)),
        nn.Flatten(),
        nn.Linear(64 * 24, 24),
    )


class Tail:
    """The exported arithmetic as a torch module: the network, with its time mean spelled out."""

    def __init__(self, cnn) -> None:
        self.module = self._make(cnn)

    @staticmethod
    def _make(cnn):
        import torch
        import torch.nn as nn

        class Module(nn.Module):
            def __init__(self) -> None:
                super().__init__()
                self.cnn = cnn

            def forward(self, features):
                # The head of the model averages over time only, which the adaptive pool states
                # as a target size of one column; a plain mean expresses it on a graph whose time
                # axis is dynamic. The frequency axis needs no pooling: the input carries exactly
                # the 24 rows that the target names.
                hidden = self.cnn[:22](features)
                pooled = hidden.mean(dim=3, keepdim=True)
                return self.cnn[24](torch.flatten(pooled, 1))

        return Module()


def reference(audio: np.ndarray) -> np.ndarray:
    """The features the graph takes, computed the way the upstream model computes them."""
    import librosa

    fmin = librosa.note_to_hz("C1") * 2 ** (-PAD_SEMI / 12)
    transformed = librosa.cqt(audio, sr=SR, hop_length=HOP, fmin=fmin, n_bins=N_BINS,
                              bins_per_octave=BINS_PER_OCT)
    kept = np.log1p(np.abs(transformed))[FIRST_BIN:FIRST_BIN + FEATURE_BINS]
    return kept.astype(np.float32)


def softmax(logits: np.ndarray) -> np.ndarray:
    weighted = np.exp(logits - logits.max())
    return weighted / weighted.sum()


def clips() -> list[tuple[str, np.ndarray]]:
    """Reference audio: a real recording when present, two triads and one chord progression."""
    import librosa

    found = []
    if FIXTURE.is_file():
        audio, _ = librosa.load(FIXTURE, sr=SR, mono=True)
        found.append((FIXTURE.stem, audio.astype(np.float32)))
    t = np.arange(int(20.0 * SR)) / SR
    for name, freqs in (
        ("C major triad", (261.63, 329.63, 392.00)),
        ("F# minor triad", (369.99, 440.00, 554.37)),
    ):
        audio = sum(0.3 * np.sin(2 * np.pi * f * t) for f in freqs)
        found.append((name, audio.astype(np.float32)))
    # I-V-vi-IV in C, five seconds per chord, with a bass root and three harmonics: bare sines
    # leave the model unsure of the key, so material of the kind it was trained on makes the
    # comparison of decisions say something.
    span = int(5.0 * SR)
    progression = np.zeros(int(20.0 * SR))
    for index, (notes, root) in enumerate((
        ((261.63, 329.63, 392.00), 65.41),      # I   C major
        ((261.63, 293.66, 392.00), 98.00),      # V   G major
        ((261.63, 329.63, 440.00), 110.00),     # vi  A minor
        ((261.63, 349.23, 440.00), 87.31),      # IV  F major
    )):
        local = np.arange(span) / SR
        segment = sum(amp * np.sin(2 * np.pi * f * harmonic * local)
                      for f in notes for harmonic, amp in ((1, 0.30), (2, 0.10), (3, 0.05)))
        segment += 0.35 * np.sin(2 * np.pi * root * local)
        # A short fade at either end keeps a chord change from reading as a percussion hit.
        ramp = min(span // 10, 2000)
        segment[:ramp] *= np.linspace(0.0, 1.0, ramp)
        segment[-ramp:] *= np.linspace(1.0, 0.0, ramp)
        progression[index * span:(index + 1) * span] = segment
    scaled = 0.35 * progression / np.abs(progression).max()
    found.append(("I-V-vi-IV in C", scaled.astype(np.float32)))
    return found


def signature_problems(model) -> list[str]:
    """The names and shapes the provider relies on, checked against the exported graph."""
    import onnx

    problems = []
    inputs = [tensor.name for tensor in model.graph.input]
    if inputs != ["features"]:
        problems.append(f"inputs are {inputs}, not ['features']")
    else:
        typed = model.graph.input[0].type.tensor_type
        dims = [dim.dim_param or dim.dim_value for dim in typed.shape.dim]
        if typed.elem_type != onnx.TensorProto.FLOAT:
            problems.append("features is not float32")
        if dims != [1, 1, FEATURE_BINS, "frames"]:
            problems.append(f"features is {dims}, not [1, 1, {FEATURE_BINS}, 'frames']")
    outputs = [tensor.name for tensor in model.graph.output]
    if outputs != ["logits"]:
        problems.append(f"outputs are {outputs}, not ['logits']")
    else:
        typed = model.graph.output[0].type.tensor_type
        dims = [dim.dim_param or dim.dim_value for dim in typed.shape.dim]
        if dims != [1, len(CLASSES)]:
            problems.append(f"logits is {dims}, not [1, {len(CLASSES)}]")
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--checkpoint", required=True, type=Path,
                        help="key_cnn_v1.pt of jhurliman/jams")
    parser.add_argument("--output", required=True, type=Path, help="directory to write into")
    parser.add_argument("--license", type=Path, default=None,
                        help="the licence text to ship, by default the LICENSE beside the checkpoint")
    parser.add_argument("--tolerance", type=float, default=SOFTMAX_TOLERANCE)
    args = parser.parse_args()

    import onnx
    import onnxruntime
    import torch

    cnn = build_cnn()
    cnn.load_state_dict(torch.load(args.checkpoint, map_location="cpu"))
    cnn.eval()
    pipeline = Tail(cnn).module.eval()

    graph_path = args.output / "key_cnn_v1.onnx"
    args.output.mkdir(parents=True, exist_ok=True)
    dummy = torch.zeros(1, 1, FEATURE_BINS, 64, dtype=torch.float32)
    torch.onnx.export(
        pipeline, (dummy,), str(graph_path),
        input_names=["features"], output_names=["logits"],
        dynamic_axes={"features": {3: "frames"}},
        opset_version=17, do_constant_folding=True,
    )
    model = onnx.load(str(graph_path))
    onnx.checker.check_model(model)
    problems = signature_problems(model)
    if problems:
        print(f"the exported graph does not carry the expected signature: {problems}",
              file=sys.stderr)
        return 1

    session = onnxruntime.InferenceSession(str(graph_path), providers=["CPUExecutionProvider"])
    failures = []
    worst = 0.0
    with torch.no_grad():
        for name, audio in clips():
            features = reference(audio)
            expected = pipeline(torch.from_numpy(features)[None, None])[0].numpy()
            produced = session.run(None, {"features": features[None, None]})[0][0]
            expected_probability = softmax(expected)
            produced_probability = softmax(produced)
            difference = float(np.abs(expected_probability - produced_probability).max())
            worst = max(worst, difference)
            same = int(expected.argmax()) == int(produced.argmax())
            print(f"{name}: graph {CLASSES[int(produced.argmax())]} "
                  f"{produced_probability.max():.3f}, torch {CLASSES[int(expected.argmax())]} "
                  f"{expected_probability.max():.3f}, softmax diff {difference:.2e}")
            if not same or difference > args.tolerance:
                failures.append((name, same, difference))
    if failures:
        print(f"the export disagrees with the reference: {failures}", file=sys.stderr)
        return 1
    print(f"the graph matches the reference on every clip, worst softmax diff {worst:.2e}")

    digest = hashlib.sha256(args.checkpoint.read_bytes()).hexdigest()
    # The package ships the upstream licence verbatim. The checkpoint's directory carries it, and a
    # path may name it explicitly when the checkpoint lives elsewhere.
    licence = args.license if args.license is not None else args.checkpoint.parent / "LICENSE"
    if not licence.is_file():
        print(f"no licence text at {licence}; pass --license to name it", file=sys.stderr)
        return 1
    (args.output / "LICENSE").write_bytes(licence.read_bytes())
    (args.output / "provenance.txt").write_text(
        f"checkpoint {args.checkpoint.name} sha256 {digest}\n"
        f"graph {graph_path.name}\n"
        f"classes {' '.join(CLASSES)}\n",
        encoding="utf-8",
    )
    print(f"wrote {graph_path} ({graph_path.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
