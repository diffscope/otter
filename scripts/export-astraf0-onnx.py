#!/usr/bin/env python3
"""Exports the upstream AstraF0 checkpoint as one ONNX graph for the astraf0 variant.

The upstream project is https://github.com/KdaiP/AstraF0. Its MIT license covers both the source
and the bundled ``astraf0/astraf0.pt`` checkpoint. The checkpoint is an export input only. The
result of this script is ``astraf0.onnx`` and the upstream ``LICENSE`` text, which the package
assembler copies into otter-astraf0 when given ``--license``.

    python scripts/export-astraf0-onnx.py --upstream /path/to/AstraF0 --output build/otter-astraf0

The graph folds the upstream log-mel front end, network, peak decoding and threshold comparison
into one pass. ``waveform`` is [1, samples] float32 PCM at 16000 Hz with at least 513 samples.
The otter provider pads shorter spans with zeros to 513 samples before the call, matching
``MelFrontend.prepare``. ``threshold`` is the scalar float32 voicing threshold. ``f0`` and
``confidence`` are [1, frames] float32 at one frame per 160 samples, with the frame count equal to
samples // 160 + 1. ``voiced`` is [1, frames] bool and is true exactly when confidence exceeds
threshold. Unvoiced entries of f0 are zero.
The otter provider removes the final boundary frame when the sample count is an exact multiple of
160, because a host span is half-open and the next span supplies that boundary.

The upstream period refinement stays disabled at its default weight 0. The F0 contract exposes no
period-weight knob, and the host slices spans to at most 15 seconds so a call stays within one of
the upstream forward pass's 1600-frame chunks.
"""

import argparse
import hashlib
import subprocess
import sys
import warnings
from pathlib import Path


UPSTREAM_URL = "https://github.com/KdaiP/AstraF0"
SAMPLE_RATE = 16000
HOP = 160
MAX_SEGMENT_DURATION = 15.0
DEFAULT_THRESHOLD = 0.06
MAX_F0_ERROR_HZ = 0.01
MAX_CONFIDENCE_ERROR = 1e-4


def export_module(upstream: Path):
    """Builds the export module around the upstream model without copying its implementation."""
    import torch
    from torch import nn

    # Import the checkout named on the command line rather than an installed package of that name.
    sys.path.insert(0, str(upstream))
    from astraf0 import AstraF0

    class ExportAstraF0(nn.Module):
        def __init__(self, model):
            super().__init__()
            self.model = model

        def forward(self, waveform, threshold):
            # The provider supplies at least 513 samples. Every host input is already at
            # SAMPLE_RATE and the graph must not resample silently.
            audio = waveform.float()
            logits = self.model.network(self.model.mel(audio))
            hz, confidence = self.model._decode(logits)
            voiced = confidence > threshold
            f0 = torch.where(voiced, hz, torch.zeros_like(hz))
            return f0, confidence, voiced

    return AstraF0().eval(), ExportAstraF0


def signature_problems(model) -> list[str]:
    """Checks the tensor names, types and dynamic axes the otter provider relies on."""
    import onnx

    problems = []

    def dimensions(value):
        return [dim.dim_param or dim.dim_value for dim in value.type.tensor_type.shape.dim]

    inputs = list(model.graph.input)
    outputs = list(model.graph.output)
    if [value.name for value in inputs] != ["waveform", "threshold"]:
        problems.append(f"inputs are {[value.name for value in inputs]}")
    else:
        waveform, threshold = inputs
        if waveform.type.tensor_type.elem_type != onnx.TensorProto.FLOAT:
            problems.append("waveform is not float32")
        dims = dimensions(waveform)
        if len(dims) != 2 or dims[0] != 1 or not isinstance(dims[1], str) or not dims[1]:
            problems.append(f"waveform is not [1, samples]: {dims}")
        if threshold.type.tensor_type.elem_type != onnx.TensorProto.FLOAT:
            problems.append("threshold is not float32")
        if dimensions(threshold):
            problems.append(f"threshold is not a scalar: {dimensions(threshold)}")

    expected_outputs = {
        "f0": onnx.TensorProto.FLOAT,
        "confidence": onnx.TensorProto.FLOAT,
        "voiced": onnx.TensorProto.BOOL,
    }
    if [value.name for value in outputs] != list(expected_outputs):
        problems.append(f"outputs are {[value.name for value in outputs]}")
    else:
        for value in outputs:
            if value.type.tensor_type.elem_type != expected_outputs[value.name]:
                problems.append(f"{value.name} has the wrong element type")
            dims = dimensions(value)
            if len(dims) != 2 or dims[0] != 1 or not isinstance(dims[1], str) or not dims[1]:
                problems.append(f"{value.name} is not [1, frames]: {dims}")
    return problems


def probes():
    """Signals used to compare the exported graph with the upstream PyTorch forward pass."""
    import numpy as np
    import torch

    for samples, threshold in ((1, 0.06), (160, 0.06), (512, 0.06), (513, 0.06), (800, 0.06),
                               (16000, 0.06), (44101, 0.06), (240000, 0.06), (16000, 0.5)):
        t = np.arange(samples, dtype=np.float32) / SAMPLE_RATE
        # A deterministic harmonic signal gives the network confidence well away from the threshold,
        # so a voiced-mask difference cannot be dismissed as a value sitting on the boundary.
        waveform = sum(
            np.sin(2.0 * np.pi * 220.0 * harmonic * t) / (1.5 * harmonic) for harmonic in range(1, 6)
        ) * 0.4
        yield samples, threshold, torch.from_numpy(waveform.astype(np.float32))[None, :]


def upstream_commit(upstream: Path) -> str:
    result = subprocess.run(["git", "-C", str(upstream), "rev-parse", "HEAD"],
                            capture_output=True, text=True, check=False)
    return result.stdout.strip() if result.returncode == 0 else "unknown"


def compare_outputs(samples: int, threshold: float, expected_f0, expected_confidence, got_f0,
                    got_confidence, got_voiced) -> dict:
    """Compares one graph invocation with the upstream tensors it must reproduce."""
    import numpy as np

    retained = samples // HOP + 1
    graph_frames = max(samples, 513) // HOP + 1
    expected_f0 = np.asarray(expected_f0).reshape(-1)
    expected_confidence = np.asarray(expected_confidence).reshape(-1)
    got_f0 = np.asarray(got_f0)
    got_confidence = np.asarray(got_confidence)
    got_voiced = np.asarray(got_voiced)
    shape_ok = (got_f0.shape == (1, graph_frames)
                and got_confidence.shape == (1, graph_frames)
                and got_voiced.shape == (1, graph_frames)
                and got_voiced.dtype == np.bool_)
    numeric = (np.issubdtype(got_f0.dtype, np.floating)
               and np.issubdtype(got_confidence.dtype, np.floating))
    expected_ok = len(expected_f0) == retained and len(expected_confidence) == retained
    if not shape_ok or not numeric or not expected_ok:
        return {
            "accepted": False, "graph_frames": graph_frames, "retained": retained,
            "hz_difference": float("inf"), "confidence_difference": float("inf"),
            "masks_equal": False, "finite": False,
        }
    f0_slice = got_f0[:, :retained].reshape(-1)
    confidence_slice = got_confidence[:, :retained].reshape(-1)
    finite = bool(np.isfinite(f0_slice).all() and np.isfinite(confidence_slice).all()
                  and np.isfinite(expected_f0).all()
                  and np.isfinite(expected_confidence).all())
    if not finite:
        return {
            "accepted": False, "graph_frames": graph_frames, "retained": retained,
            "hz_difference": float("inf"), "confidence_difference": float("inf"),
            "masks_equal": False, "finite": False,
        }
    hz_difference = float(np.abs(f0_slice - expected_f0).max())
    confidence_difference = float(np.abs(confidence_slice - expected_confidence).max())
    expected_voiced = expected_confidence > np.float32(threshold)
    masks_equal = bool(np.array_equal(got_voiced[:, :retained].reshape(-1), expected_voiced))
    accepted = (masks_equal and hz_difference <= MAX_F0_ERROR_HZ
                and confidence_difference <= MAX_CONFIDENCE_ERROR)
    return {
        "accepted": accepted, "graph_frames": graph_frames, "retained": retained,
        "hz_difference": hz_difference, "confidence_difference": confidence_difference,
        "masks_equal": masks_equal, "finite": True,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--upstream", required=True, type=Path,
                        help=f"checkout of {UPSTREAM_URL}")
    parser.add_argument("--output", required=True, type=Path,
                        help="directory for astraf0.onnx, LICENSE and provenance.txt")
    parser.add_argument("--license", type=Path, default=None,
                        help="license text to ship (default: LICENSE in the upstream checkout)")
    args = parser.parse_args()

    import numpy as np
    import onnx
    import onnxruntime
    import torch

    upstream = args.upstream.resolve()
    checkpoint = upstream / "astraf0" / "astraf0.pt"
    licence = args.license if args.license is not None else upstream / "LICENSE"
    if not checkpoint.is_file():
        print(f"no AstraF0 checkpoint at {checkpoint}", file=sys.stderr)
        return 1
    if not licence.is_file():
        print(f"no license text at {licence}; pass --license to name it", file=sys.stderr)
        return 1

    model, wrapper_type = export_module(upstream)
    wrapper = wrapper_type(model).eval()
    args.output.mkdir(parents=True, exist_ok=True)
    graph_path = args.output / "astraf0.onnx"
    dummy = torch.zeros((1, SAMPLE_RATE), dtype=torch.float32)
    threshold = torch.tensor(DEFAULT_THRESHOLD, dtype=torch.float32)
    with warnings.catch_warnings():
        # torch 2.8's dynamo exporter warns about dynamic_axes even when the export succeeds and
        # the signature checks below confirm that both declared axes remain dynamic.
        warnings.filterwarnings("ignore", message=".*dynamic_axes.*not recommended.*")
        torch.onnx.export(
            wrapper,
            (dummy, threshold),
            str(graph_path),
            dynamo=True,
            input_names=["waveform", "threshold"],
            output_names=["f0", "confidence", "voiced"],
            dynamic_axes={
                "waveform": {1: "samples"},
                "f0": {1: "frames"},
                "confidence": {1: "frames"},
                "voiced": {1: "frames"},
            },
            opset_version=18,
            external_data=False,
            optimize=True,
            verbose=False,
        )
    exported = onnx.load(str(graph_path))
    onnx.checker.check_model(exported)
    problems = signature_problems(exported)
    if problems:
        print(f"the exported graph does not carry the expected signature: {problems}",
              file=sys.stderr)
        return 1

    session = onnxruntime.InferenceSession(str(graph_path), providers=["CPUExecutionProvider"])
    failures = []
    worst_hz = 0.0
    worst_confidence = 0.0
    with torch.inference_mode():
        for samples, limit, waveform in probes():
            graph_waveform = (
                torch.nn.functional.pad(waveform, (0, 513 - samples))
                if samples <= 512 else waveform
            )
            expected_f0, expected_confidence = model(waveform, SAMPLE_RATE, threshold=limit)
            got_f0, got_confidence, got_voiced = session.run(
                None, {"waveform": graph_waveform.numpy(),
                       "threshold": np.array(limit, dtype=np.float32)})
            checked = compare_outputs(samples, limit, expected_f0.numpy(),
                                      expected_confidence.numpy(), got_f0, got_confidence,
                                      got_voiced)
            worst_hz = max(worst_hz, checked["hz_difference"])
            worst_confidence = max(worst_confidence, checked["confidence_difference"])
            print(f"samples {samples}, threshold {limit}: graph frames "
                  f"{checked['graph_frames']}, retained {checked['retained']}, "
                  f"max f0 diff {checked['hz_difference']:.2e} Hz, "
                  f"max confidence diff {checked['confidence_difference']:.2e}, "
                  f"mask {'equal' if checked['masks_equal'] else 'DIFFERS'}")
            if not checked["accepted"]:
                failures.append((samples, limit))
    if failures:
        print(f"the export disagrees with the upstream reference: {failures}", file=sys.stderr)
        return 1
    print(f"the graph matches the upstream reference, worst f0 diff {worst_hz:.2e} Hz, "
          f"worst confidence diff {worst_confidence:.2e}")

    digest = hashlib.sha256(checkpoint.read_bytes()).hexdigest()
    (args.output / "LICENSE").write_bytes(licence.read_bytes())
    (args.output / "provenance.txt").write_text(
        f"upstream {UPSTREAM_URL}\n"
        f"upstream-commit {upstream_commit(upstream)}\n"
        f"checkpoint {checkpoint.name} sha256 {digest}\n"
        f"graph {graph_path.name} sha256 {hashlib.sha256(graph_path.read_bytes()).hexdigest()}\n"
        f"sample-rate {SAMPLE_RATE}\n"
        f"frame-interval 0.01\n"
        f"minimum-samples 513\n"
        f"max-segment-duration {MAX_SEGMENT_DURATION}\n"
        f"default-threshold {DEFAULT_THRESHOLD}\n"
        f"period-weight 0.0\n"
        f"license MIT (upstream code and bundled weights)\n",
        encoding="utf-8",
        newline="\n",
    )
    print(f"wrote {graph_path} ({graph_path.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
