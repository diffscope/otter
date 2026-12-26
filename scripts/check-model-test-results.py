#!/usr/bin/env python3
"""Requires the fixture-backed model tests to have run and passed in a CTest JUnit report."""

import sys
import xml.etree.ElementTree as ET

MODEL_TESTS = (
    "test_AstraF0Interpreter",
    "test_RmvpeInterpreter",
    "test_GameInterpreter",
    "test_HfaInterpreter",
    "test_TifaInterpreter",
    "test_BeatThisInterpreter",
    "test_KeyInterpreter",
)


def failures(report_path):
    """Returns one explanation per model test that was absent, skipped or unsuccessful."""
    root = ET.parse(report_path).getroot()
    found = {}
    for case in root.iter("testcase"):
        name = case.attrib.get("name", "")
        if name not in MODEL_TESTS:
            continue
        status = case.attrib.get("status", "run").strip().lower()
        children = {child.tag.lower() for child in case}
        found[name] = (status == "run" and not children.intersection({"failure", "error", "skipped"}))
    return [f"{name}: " + ("did not pass" if name in found else "did not run")
            for name in MODEL_TESTS if not found.get(name, False)]


def main():
    if len(sys.argv) != 2:
        print("usage: check-model-test-results.py <ctest-junit.xml>", file=sys.stderr)
        return 2
    try:
        problems = failures(sys.argv[1])
    except (OSError, ET.ParseError) as error:
        print(f"cannot read CTest JUnit report: {error}", file=sys.stderr)
        return 1
    for problem in problems:
        print(f"required model test did not pass: {problem}", file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    raise SystemExit(main())
