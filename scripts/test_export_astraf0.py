"""Tests for the AstraF0 export verification gate.

The real export needs the upstream checkout and PyTorch. These cases exercise the pure comparison
that decides whether an exported graph may be packaged.
"""

import importlib.util
import unittest
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent


def load_exporter():
    spec = importlib.util.spec_from_file_location("export_astraf0",
                                                  HERE / "export-astraf0-onnx.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


exporter = load_exporter()


class OutputGate(unittest.TestCase):
    def setUp(self):
        self.expected_f0 = np.array([0.0, 220.0], dtype=np.float32)
        self.expected_confidence = np.array([0.02, 0.8], dtype=np.float32)
        self.got_f0 = np.array([[0.0001, 220.0002, 0.0, 0.0]], dtype=np.float32)
        self.got_confidence = np.array([[0.02, 0.8, 0.0, 0.0]], dtype=np.float32)
        self.got_voiced = np.array([[False, True, False, False]], dtype=bool)

    def check(self, **changes):
        values = {
            "samples": 200, "threshold": 0.06, "expected_f0": self.expected_f0,
            "expected_confidence": self.expected_confidence, "got_f0": self.got_f0,
            "got_confidence": self.got_confidence, "got_voiced": self.got_voiced,
        }
        values.update(changes)
        return exporter.compare_outputs(**values)

    def test_matching_outputs_pass(self):
        result = self.check()
        self.assertTrue(result["accepted"])
        self.assertEqual(result["graph_frames"], 4)
        self.assertEqual(result["retained"], 2)

    def test_shifted_confidence_is_rejected(self):
        result = self.check(got_confidence=self.got_confidence + 0.01)
        self.assertFalse(result["accepted"])
        self.assertGreater(result["confidence_difference"], exporter.MAX_CONFIDENCE_ERROR)

    def test_non_finite_confidence_is_rejected(self):
        confidence = self.got_confidence.copy()
        confidence[0, 1] = np.nan
        result = self.check(got_confidence=confidence)
        self.assertFalse(result["accepted"])
        self.assertFalse(result["finite"])
        self.assertEqual(result["confidence_difference"], float("inf"))

    def test_non_finite_frequency_is_rejected(self):
        for value in (np.nan, np.inf, -np.inf):
            with self.subTest(value=value):
                frequency = self.got_f0.copy()
                frequency[0, 0] = value
                result = self.check(got_f0=frequency)
                self.assertFalse(result["accepted"])
                self.assertFalse(result["finite"])

    def test_frequency_tolerance_is_enforced(self):
        frequency = self.got_f0.copy()
        frequency[0, 1] += 0.02
        self.assertFalse(self.check(got_f0=frequency)["accepted"])

    def test_voicing_mask_must_match(self):
        voiced = self.got_voiced.copy()
        voiced[0, 1] = False
        self.assertFalse(self.check(got_voiced=voiced)["accepted"])

    def test_shapes_and_types_must_match(self):
        self.assertFalse(self.check(got_confidence=self.got_confidence[:, :3])["accepted"])
        self.assertFalse(self.check(got_f0=self.got_f0.astype(np.int64))["accepted"])
        self.assertFalse(self.check(got_voiced=self.got_voiced.astype(np.int32))["accepted"])


if __name__ == "__main__":
    unittest.main()
