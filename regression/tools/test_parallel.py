"""Exercise the regression entry point without touching a real build tree."""
from concurrent.futures import Future
import fcntl
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import lite
from cxx import compiler_env
from design_routes import invoke
from parallel import dispatch
from staged_tests import StagedTests

ROOT = Path(__file__).resolve().parents[2]


class RegressionRunnerTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        for name in ("regression.sh", "regression/tools/cxx.py", "regression/tools/lite.py",
                     "regression/tools/parallel.py", "regression/tools/pipeline_checks.py",
                     "rtlzz/regression.sh", "rtlzz/scripts/regression.py",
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
            for jobs in (None, "1", "6", "16"):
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

    def test_delegation_and_failure_logs(self):
        # Deliberately emit the expected marker in the wrong phase. A successful
        # exit and the generator's stdout must not hide a broken driver.
        (self.root / "regression/staged_pipeline").mkdir()
        (self.root / "regression/staged_pipeline/Main.utb").touch()
        for name, expected in (("generator_staged_pipeline.py", "sim,rtl"),
                               ("generator_pipeline.py", None), ("smoke_paths.py", None)):
            scheduled = set(expected.split(",")) if expected else set()
            (self.root / "regression" / name).write_text(
                "import os\nfrom tools.pipeline_checks import scheduled_backends\n"
                f"assert os.getenv('VUL_SCHEDULED_BACKENDS') == {expected!r}\n"
                f"assert scheduled_backends() == {scheduled!r}\n")
        self.script("build/vulrtlgen", '''while [ "$1" != "-o" ]; do shift; done
mkdir -p "$2"
echo STAGED direct PASS
printf '#!/bin/sh\\necho STAGED direct BROKEN\\n' > "$2/run.sh"
chmod +x "$2/run.sh"
''')
        with patch.dict(os.environ, VUL_SCHEDULED_BACKENDS="sim,rtl,circt"):
            for level in ("lite", "full"):
                result = self.invoke(level)
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                self.assertIn("[FAIL] staged_pipeline-rtl", result.stdout)
                self.assertIn("6 passed, 1 failed", result.stdout)
                self.assertIn("Missing STAGED direct PASS", result.stderr)
                logs = self.root / "build"
                if level == "lite":
                    logs /= "regression/lite"
                log = (logs / "staged_pipeline-rtl.log").read_text()
                self.assertIn("STAGED direct BROKEN", log)
                self.assertIn("Missing STAGED direct PASS", log)
                self.assertNotIn("BROKEN", (logs / "staged_pipeline-sim.log").read_text())

    def test_pipeline_marker(self):
        (self.root / "regression/pipeline").mkdir()
        (self.root / "regression/pipeline/Main.utb").touch()
        self.script("build/vulsimgen", '''while [ "$1" != "-o" ]; do shift; done
mkdir -p "$2"
echo PIPELINE PASS latency=3
printf '#!/bin/sh\\necho PIPELINE PASS latency=30\\n' > "$2/run.sh"
chmod +x "$2/run.sh"
''')
        self.script("build/vulrtlgen", "exit 9\n")
        result = subprocess.run(
            [sys.executable, "regression/tools/lite.py", "regression/pipeline/Main.utb"],
            cwd=self.root, capture_output=True, text=True, timeout=10,
            env=compiler_env(PATH=f"{self.root}:{os.environ['PATH']}",
                             VUL_REGRESSION_LEVEL="full", VUL_REGRESSION_CIRCT="1"))
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("0 passed, 3 failed", result.stdout)
        self.assertIn("Missing PIPELINE PASS latency=3", result.stderr)
        for backend in ("rtl", "circt"):
            log = (self.root / f"build/pipeline-{backend}.log").read_text()
            self.assertIn("exit status 9", log)
            self.assertEqual("--circt" in log, backend == "circt")

    def test_partial_plan(self):
        tasks = [(source, "") for source in lite.FIXTURES]
        tasks += [(lite.PIPELINE, "sim"), (lite.STAGED, "rtl"),
                  (ROOT / "example/staged_pipeline/Main.utb", "circt")]
        plan = lite.task_plan(tasks, 4, None)
        scheduled = {src.name: backends for _, (src, backend, _, _, backends) in plan if not backend}
        self.assertEqual(scheduled, {"generator_pipeline.py": "sim",
                                     "generator_staged_pipeline.py": "rtl"})

    def test_long_suites_precede_short_tasks(self):
        names = ["smoke_paths.py", "vulir.py", "vulir_replay.py"]
        tasks = [(ROOT / "regression" / name, "") for name in names]
        order = [args[0].name for _, args in lite.task_plan(tasks, 16, None)]
        self.assertEqual(order, ["vulir.py", "vulir_replay.py", "smoke_paths.py"])

    def test_discovered_plan(self):
        # Simulate the entire current tree. Charge all submitted slots until
        # dispatch yields the result, including nested pools.
        class Pool:
            used = peak = 0

            def submit(self, worker, *args):
                self.used += args[3]
                self.peak = max(self.peak, self.used)
                future = Future()
                future.set_result(worker(*args))
                return future

        tasks = [(src, "") for src in (ROOT / "regression").glob("*.py")]
        tasks += [(src, backend) for src in (ROOT / "regression").glob("*/Main.utb")
                  for backend in ("sim", "rtl", "circt")]
        for full in (False, True):
            for jobs in (1, 2, 3, 4, 5, 16):
                with self.subTest(full=full, jobs=jobs), patch.object(lite, "FULL", full):
                    plan = list(lite.task_plan(tasks, jobs, None))
                    self.assertEqual([args[0].name for _, args in plan[:2]],
                                     ["vulir_static.py", "generator_staged_pipeline.py"])
                    if full:
                        self.assertEqual(plan[0][0], min(4, (jobs + 1) // 2))
                    else:
                        self.assertEqual(plan[0][0], 2 if jobs >= 5 else 1)
                    self.assertEqual(plan[1][0], 2 if jobs >= 4 or (jobs == 3 and not full) else 1)
                    if jobs > 1:
                        self.assertLessEqual(plan[0][0] + plan[1][0], jobs)
                    for reserved, args in plan:
                        self.assertGreater(reserved, 0)
                        self.assertEqual(reserved, args[3])
                    pool = Pool()
                    finished = []
                    for (source, backend, _, slots, _), _ in dispatch(pool, lambda *args: None, plan, jobs):
                        pool.used -= slots
                        finished.append((source, backend))
                    self.assertCountEqual(finished, tasks)
                    self.assertEqual((pool.peak, pool.used), (jobs, 0))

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
