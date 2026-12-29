"""Exercise the regression entry point without touching a real build tree."""
from concurrent.futures import Future
import fcntl
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from cxx import compiler_env
from design_routes import invoke
from parallel import dispatch

ROOT = Path(__file__).resolve().parents[2]


class RegressionRunnerTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        for name in ("regression.sh", "regression/tools/cxx.py", "regression/tools/lite.py",
                     "regression/tools/parallel.py", "rtlzz/regression.sh", "rtlzz/scripts/regression.py",
                     "rtlzz/scripts/cxx.py"):
            dest = self.root / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(ROOT / name, dest)
        (self.root / "regression/smoke").mkdir()
        (self.root / "regression/smoke/Main.utb").touch()
        (self.root / "regression/smoke_paths.py").write_text(
            'import os\nassert os.environ["CMAKE_BUILD_PARALLEL_LEVEL"] == "1"\n'
            'assert os.environ["MAKEFLAGS"].endswith("-j1")\n')
        (self.root / "build").mkdir()
        self.script("cmake", 'echo "$@" >> commands\n')
        self.script("verilator", "echo .\n")
        for tool in ("vulsimgen", "vulrtlgen"):
            self.script("build/" + tool, '''while [ "$1" != "-o" ]; do shift; done
mkdir -p "$2"
printf '#!/bin/sh\\nexit 0\\n' > "$2/run.sh"
chmod +x "$2/run.sh"
''')

    def script(self, name, body):
        path = self.root / name
        path.write_text("#!/bin/sh\nset -eu\n" + body)
        path.chmod(0o755)

    def invoke(self, level, jobs=None, script="regression.sh", legacy=None):
        env = compiler_env(PATH=f"{self.root}:{os.environ['PATH']}", MAKEFLAGS="-j32")
        env.pop("VUL_REGRESSION_JOBS", None)
        env.pop("RTLZZ_JOBS", None)
        if legacy is not None:
            env["RTLZZ_JOBS"] = legacy
        if jobs is not None:
            env["VUL_REGRESSION_JOBS"] = jobs
        return subprocess.run(["bash", script, level, "--no-circt"], cwd=self.root, env=env,
                              capture_output=True, text=True, timeout=10)

    def test_build_and_test_limits(self):
        for level in ("lite", "full"):
            for jobs in (None, "1", "6"):
                with self.subTest(level=level, jobs=jobs):
                    result = self.invoke(level, jobs)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    limit = jobs or "4"
                    last = (self.root / "commands").read_text().splitlines()[-1]
                    self.assertEqual(last, f"--build build --parallel {limit}")
                    self.assertIn(f"parallelism {limit},", result.stdout)
                    self.assertIn("3 passed, 0 failed", result.stdout)
                    if level == "full":
                        self.assertIn("Results: 2 passed, 0 failed", result.stdout)

    def test_reject_before_configure(self):
        for script in ("regression.sh", "rtlzz/regression.sh"):
            for value in ("", "0", "-2", "1.5", "bad"):
                result = self.invoke("lite", value, script)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("VUL_REGRESSION_JOBS", result.stderr)
            with (self.root / "build/.regression.lock").open("a") as lock:
                fcntl.flock(lock, fcntl.LOCK_EX)
                for level in ("lite", "full"):
                    result = self.invoke(level, script=script)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("already running", result.stderr)
        self.assertFalse((self.root / "commands").exists())

    def test_relative_compiler_path(self):
        (self.root / "regression/smoke_paths.py").write_text(
            'import os\nassert os.environ["VUL_CXX"] == os.environ["EXPECTED_CXX"]\n')
        compiler = "Clang 18/clang++"
        result = subprocess.run(["bash", "../regression.sh", "lite", "--no-circt"],
                                cwd=self.root / "build", capture_output=True, text=True, timeout=10,
                                env=dict(os.environ, PATH=f"{self.root}:{os.environ['PATH']}",
                                         VUL_CXX=compiler, EXPECTED_CXX=str(self.root / "build" / compiler)))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_relative_compiler_in_generated_project(self):
        self.script("clang", 'echo "$0"\n')
        driver = self.root / "clang++ 18"
        driver.symlink_to("clang")
        self.script("build/run.sh", 'exec "$VUL_CXX"\n')
        out = self.root / "build"
        relative = os.path.relpath(driver)
        with patch.dict(os.environ, VUL_CXX=relative):
            self.assertEqual(invoke(out, out / "run.sh").strip(), str(driver))
            self.assertEqual(os.environ["VUL_CXX"], relative)

    def test_rtlzz_build_limit_and_lock_release_on_failure(self):
        # Read the real plan, but stop at the simulated build before any cases run.
        (self.root / "rtlzz/testv2").symlink_to(ROOT / "rtlzz/testv2")
        self.script("cmake", 'echo "$@" >> commands\n[ "$1" != "--build" ]\n')
        for level, jobs, legacy, expected in (("lite", None, "12", 4), ("full", "3", None, 3),
                                               ("full", "4", "2", 2)):
            result = self.invoke(level, jobs, "rtlzz/regression.sh", legacy)
            self.assertEqual(result.returncode, 1)
            self.assertIn(f"{expected} jobs,", result.stdout)
            last = (self.root / "rtlzz/commands").read_text().splitlines()[-1]
            self.assertIn(f"--parallel {expected}", last)

    def test_nested_jobs_share_slots(self):
        # Keep finished tasks charged until the scheduler collects their results.
        class Pool:
            used = peak = 0

            def submit(self, worker, slots):
                self.used += slots
                self.peak = max(self.peak, self.used)
                future = Future()
                future.set_result(worker(slots))
                return future

        pool = Pool()
        plan = [(n, (n,)) for n in (2, 1, 1, 2, 2, 1)]
        for _, slots in dispatch(pool, int, plan, 4):
            pool.used -= slots
        self.assertEqual((pool.peak, pool.used), (4, 0))


if __name__ == "__main__":
    unittest.main()
