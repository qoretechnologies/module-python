#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Unit and regression tests for cmake/CheckDoxInputs.cmake (qore#9304)."""

import pathlib
import re
import subprocess
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
CHECK_SCRIPT = REPO_ROOT / "cmake" / "CheckDoxInputs.cmake"
CMAKELISTS = REPO_ROOT / "CMakeLists.txt"
CHECK_TARGET = "PYTHON_CHECK_DOX_INPUTS"
HAS_TWO_PHASE_DOCS = False


def run_check(dox_inputs):
    cmd = ["cmake"]
    if dox_inputs is not None:
        cmd.append(f"-DDOX_INPUTS={dox_inputs}")
    cmd.extend(["-P", str(CHECK_SCRIPT)])
    return subprocess.run(cmd, capture_output=True, text=True, check=False)


class CheckDoxInputsTest(unittest.TestCase):
    def test_valid_files_succeed(self):
        with tempfile.TemporaryDirectory() as tmp:
            a = pathlib.Path(tmp) / "a.dox"
            b = pathlib.Path(tmp) / "b.dox.h"
            a.write_text("/** @mainpage */\n", encoding="utf-8")
            b.write_text("/** @class Foo */\n", encoding="utf-8")
            self.assertTrue(a.is_file())
            self.assertTrue(b.is_file())
            res = run_check(f"{a};{b}")
            self.assertEqual(res.returncode, 0, res.stderr)

    def test_single_missing_file_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            missing = pathlib.Path(tmp) / "nonexistent.dox.h"
            self.assertFalse(missing.exists())
            res = run_check(str(missing))
            self.assertNotEqual(res.returncode, 0)
            self.assertIn("Missing Doxygen input file(s):", res.stderr)
            self.assertIn(str(missing), res.stderr)

    def test_partial_missing_with_valid_siblings_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            valid = pathlib.Path(tmp) / "mainpage.dox"
            valid.write_text("/** @mainpage */\n", encoding="utf-8")
            missing = pathlib.Path(tmp) / "missing_class.dox.h"
            self.assertTrue(valid.is_file())
            self.assertFalse(missing.exists())
            res = run_check(f"{valid};{missing}")
            self.assertNotEqual(res.returncode, 0)
            self.assertIn("Missing Doxygen input file(s):", res.stderr)
            self.assertIn(str(missing), res.stderr)

    def test_directory_entry_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = pathlib.Path(tmp) / "subdir"
            d.mkdir()
            self.assertTrue(d.is_dir())
            res = run_check(str(d))
            self.assertNotEqual(res.returncode, 0)
            self.assertIn("Missing Doxygen input file(s):", res.stderr)
            self.assertIn(str(d), res.stderr)

    def test_empty_or_unset_inputs_fail(self):
        for val in (None, ""):
            res = run_check(val)
            self.assertNotEqual(res.returncode, 0)
            self.assertIn("DOX_INPUTS is empty", res.stderr)

    def test_empty_only_list_fails(self):
        for val in (";", ";;", ";;;"):
            res = run_check(val)
            self.assertNotEqual(res.returncode, 0, f"expected failure for {val!r}")
            self.assertIn("DOX_INPUTS is empty", res.stderr)

    def test_cmake_false_missing_paths_fail(self):
        with tempfile.TemporaryDirectory() as tmp:
            notfound = pathlib.Path(tmp) / "foo-NOTFOUND"
            self.assertFalse(notfound.exists())
            for val in (str(notfound), "off", "FALSE", "0"):
                self.assertFalse(pathlib.Path(val).exists())
                res = run_check(val)
                self.assertNotEqual(res.returncode, 0, f"expected failure for {val!r}")
                self.assertIn("Missing Doxygen input file(s):", res.stderr)
                self.assertIn(val, res.stderr)

    def test_space_joined_paths_regression_9304_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            a = pathlib.Path(tmp) / "mainpage.dox"
            b = pathlib.Path(tmp) / "QC_Class.dox.h"
            a.write_text("/** @mainpage */\n", encoding="utf-8")
            b.write_text("/** @class Class */\n", encoding="utf-8")
            self.assertTrue(a.is_file())
            self.assertTrue(b.is_file())
            joined = f"{a} {b}"
            self.assertFalse(pathlib.Path(joined).exists())
            res = run_check(joined)
            self.assertNotEqual(res.returncode, 0)
            self.assertIn("Missing Doxygen input file(s):", res.stderr)
            self.assertIn(joined, res.stderr)

    def test_cmakelists_does_not_flatten_module_dox_input(self):
        text = CMAKELISTS.read_text(encoding="utf-8")
        self.assertIsNone(
            re.search(r"string\s*\(\s*REPLACE\b[^)]*\bMODULE_DOX_INPUT\b", text, re.IGNORECASE | re.DOTALL),
            "CMakeLists.txt must not flatten MODULE_DOX_INPUT with string(REPLACE ...)",
        )
        self.assertIsNone(
            re.search(r"list\s*\(\s*JOIN\s+MODULE_DOX_INPUT\b", text, re.IGNORECASE | re.DOTALL),
            "CMakeLists.txt must not flatten MODULE_DOX_INPUT with list(JOIN ...)",
        )

    def test_cmakelists_wires_check_target_into_docs_targets(self):
        text = CMAKELISTS.read_text(encoding="utf-8")
        self.assertRegex(
            text,
            rf"add_custom_target\s*\(\s*{CHECK_TARGET}\b[^)]*CheckDoxInputs\.cmake",
            f"CMakeLists.txt must define {CHECK_TARGET} invoking CheckDoxInputs.cmake",
        )
        self.assertRegex(
            text,
            rf"add_dependencies\s*\(\s*docs-module\s+[^)]*\b{CHECK_TARGET}\b",
            f"CMakeLists.txt must wire {CHECK_TARGET} as a dependency of docs-module",
        )
        if HAS_TWO_PHASE_DOCS:
            self.assertRegex(
                text,
                rf"add_dependencies\s*\(\s*docs-module-final\s+[^)]*\b{CHECK_TARGET}\b",
                f"CMakeLists.txt must wire {CHECK_TARGET} as a dependency of docs-module-final",
            )


if __name__ == "__main__":
    unittest.main()
