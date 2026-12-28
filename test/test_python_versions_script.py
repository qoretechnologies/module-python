#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Tests test/docker_test/test-ubuntu-python-versions.sh with a stub in place of test-ubuntu.sh."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parent / "docker_test/test-ubuntu-python-versions.sh"
SHA = "0123456789abcdef" * 4
# logs its environment, leaves traces that the next version must not see, and fails or hangs as told
STUB = """#!/bin/bash
. "$ENV_FILE"
echo "$PYTHON_SRC_VERSION $PYTHON_SRC_SHA256 $PYTHON_PREFIX $(basename "$PWD") build:$(ls -d build 2>/dev/null)" \
"marker:$MARKER src:$MODULE_SRC_DIR" >> "$STUB_LOG"
mkdir build
echo "export MARKER=$PYTHON_SRC_VERSION MODULE_SRC_DIR=$PWD" >> "$ENV_FILE"
case " $STUB_HANG " in *" $PYTHON_SRC_VERSION "*) exec tail -f /dev/null ;; esac
case " $STUB_FAIL " in *" $PYTHON_SRC_VERSION "*) exit 3 ;; esac
exit 0
"""


class PythonVersionsScriptTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        tests = self.dir / "src/test/docker_test"
        tests.mkdir(parents=True)
        # a build directory of the checkout is not used
        (self.dir / "src/build").mkdir()
        (self.dir / "tmp").mkdir()
        self.script = tests / SCRIPT.name
        shutil.copy2(SCRIPT, self.script)
        stub = tests / "test-ubuntu.sh"
        stub.write_text(STUB)
        stub.chmod(0o755)
        (self.dir / "env.sh").write_text("export IMAGE=1\n")

    def run_script(self, *versions, **env):
        log = self.dir / "log"
        log.write_text("")
        rv = subprocess.run([self.script, *versions], capture_output=True, text=True, timeout=60, check=False, env={
            **os.environ, "ENV_FILE": str(self.dir / "env.sh"), "TMPDIR": str(self.dir / "tmp"),
            "STUB_LOG": str(log), "MODULE_SRC_DIR": "/not/used", **env})
        # nothing is left, and the environment file of the image is not changed
        self.assertEqual([], list((self.dir / "tmp").iterdir()))
        self.assertEqual("export IMAGE=1\n", (self.dir / "env.sh").read_text())
        results = [line.split(", ")[0] for line in rv.stdout.partition("\nResults:\n")[2].splitlines()]
        return rv, results, log.read_text().splitlines()

    @staticmethod
    def args(*versions):
        return [f"{version}:{SHA}" for version in versions]

    def test_all_pass(self):
        rv, results, log = self.run_script(*self.args("3.11.17", "3.16.0a1"))
        self.assertEqual(0, rv.returncode, rv.stderr)
        self.assertEqual(["== Python 3.11.17: passed", "== Python 3.16.0a1: passed"], results)
        # each version has its own directories and environment
        self.assertEqual([f"{v} {SHA} /opt/cpython-{v} python-{v} build: marker: src:" for v in ("3.11.17", "3.16.0a1")],
                         log)

    def test_failure_does_not_stop_the_others(self):
        for failed in ("3.11.17", "3.12.16", "3.13.18"):
            with self.subTest(failed=failed):
                rv, results, log = self.run_script(*self.args("3.11.17", "3.12.16", "3.13.18"), STUB_FAIL=failed)
                self.assertEqual(1, rv.returncode)
                self.assertEqual([f"== Python {v}: " + ("FAILED (exit code 3)" if v == failed else "passed")
                                  for v in ("3.11.17", "3.12.16", "3.13.18")], results)
                self.assertEqual(3, len(log))

    def test_time_limit(self):
        rv, results, log = self.run_script(*self.args("3.11.17", "3.12.16"), STUB_HANG="3.11.17",
                                           PYTHON_VERSION_TIME_LIMIT="1s")
        self.assertEqual(1, rv.returncode)
        self.assertTrue(results[0].startswith("== Python 3.11.17: FAILED (time limit"), results)
        self.assertEqual("== Python 3.12.16: passed", results[1])
        self.assertEqual(2, len(log))

    def test_missing_environment_file(self):
        rv, results, log = self.run_script(*self.args("3.11.17"), ENV_FILE=str(self.dir / "missing"))
        self.assertEqual(1, rv.returncode)
        self.assertEqual(["== Python 3.11.17: FAILED (exit code 1)"], results)
        self.assertEqual([], log)

    def test_invalid_arguments(self):
        for args in ([], ["3.11.17"], ["3.11.17:abc"], ["3.11:" + SHA], self.args("3.11.17") + ["../x:" + SHA]):
            with self.subTest(args=args):
                rv, results, log = self.run_script(*args)
                self.assertEqual(2, rv.returncode)
                self.assertEqual([], results)
                self.assertEqual([], log)


if __name__ == "__main__":
    unittest.main()
