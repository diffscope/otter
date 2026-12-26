"""Tests for the CI gate that requires fixture model tests to have actually run."""

import importlib.util
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("model_test_results",
                                              HERE / "check-model-test-results.py")
gate = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gate)


class ResultGate(unittest.TestCase):
    def check(self, cases):
        body = "".join(f"<testcase {case}/>" for case in cases)
        with tempfile.TemporaryDirectory(prefix="otter-junit-") as directory:
            path = Path(directory) / "report.xml"
            path.write_text(f"<testsuite>{body}</testsuite>", encoding="utf-8")
            return gate.failures(path)

    def test_all_passed(self):
        cases = [f'name="{name}" status="run"' for name in gate.MODEL_TESTS]
        self.assertEqual(self.check(cases), [])

    def test_skipped_model_test_fails(self):
        cases = [f'name="{name}" status="run"' for name in gate.MODEL_TESTS]
        cases[-1] = f'name="{gate.MODEL_TESTS[-1]}" status="notrun"><skipped/></testcase><testcase'
        problems = self.check(cases)
        self.assertEqual(len(problems), 1)
        self.assertIn(gate.MODEL_TESTS[-1], problems[0])

    def test_missing_and_failed_tests_fail(self):
        cases = [f'name="{gate.MODEL_TESTS[0]}" status="fail"><failure/></testcase><testcase']
        problems = self.check(cases)
        self.assertEqual(len(problems), len(gate.MODEL_TESTS))

    def test_optional_real_model_results_are_ignored(self):
        cases = [f'name="{name}" status="run"' for name in gate.MODEL_TESTS]
        cases.append('name="test_AstraF0Interpreter_RealModels" status="notrun"')
        self.assertEqual(self.check(cases), [])


if __name__ == "__main__":
    unittest.main()
