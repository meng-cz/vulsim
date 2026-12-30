"""Small staged-pipeline tests imported by test_parallel.py."""
from contextlib import redirect_stdout
from io import StringIO
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

with patch.object(sys, "path", [str(Path(__file__).resolve().parents[1]), *sys.path]):
    import generator_staged_pipeline as staged


class StagedTests(unittest.TestCase):
    def test_lite_diagnostics(self):
        with tempfile.TemporaryDirectory() as tmp:
            cases = staged.write_cases(Path(tmp))
        negatives = {name: code for name, code in cases.items() if code}
        negatives.update(new_shared="E_SP_ENTRY", new_backend="E_SP_NEW")
        seen = {"sim": {}, "rtl": {}, "circt": {}}

        def record(times, phase, command, error):
            backend = "circt" if "--circt" in command else ("rtl" if command[0].name == "vulrtlgen" else "sim")
            name = command[command.index("-m") + 1].parent.name
            seen[backend][name] = error

        with patch.dict(os.environ), redirect_stdout(StringIO()), patch.object(sys, "argv", ["staged"]), \
                patch.multiple(staged, LITE=True, CIRCT=True, run=record, write_cases=lambda root: negatives):
            staged.main()
        self.assertEqual(seen["sim"], negatives)
        for backend in ("rtl", "circt"):
            hardware = seen[backend]
            self.assertEqual(set(hardware.values()), set(negatives.values()))
            self.assertIn("new_shared", hardware)
            self.assertIn("new_backend", hardware)
            for code, (first, *others) in staged.SHARED_DIAGNOSTICS.items():
                self.assertEqual(hardware[first], code)
                self.assertTrue(hardware.keys().isdisjoint(others))
        negatives["switch_entry"] = "E_SP_NEW"
        self.assertNotIn("double_push", staged.lite_sim_only(negatives))

    def test_only_scheduled_driver_is_delegated(self):
        for args in ([], ["--case", "direct"], ["--backend", "all"], ["--run", "."]):
            with patch.dict(os.environ), redirect_stdout(StringIO()), patch.object(sys, "argv", ["staged", *args]), \
                    patch.multiple(staged, LITE=False, CIRCT=True, scheduled_backends=lambda: {"sim", "rtl"},
                                   write_cases=lambda root: {"direct": None}, run=lambda *args: None), \
                    patch.object(staged, "simulate", return_value="STAGED direct PASS") as simulate, \
                    patch.object(staged, "check_timeline") as trace, \
                    patch.object(staged, "check_release", return_value="generated") as release:
                staged.main()
            backends = [call.args[1] for call in simulate.call_args_list]
            self.assertEqual(backends, ["sim", "rtl", "circt"] if args else ["sim", "circt"])
            trace.assert_called_once()
            self.assertEqual(release.call_count, 2)

    def test_wrong_diagnostic_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            tool = Path(tmp) / "build/vulsimgen"
            tool.parent.mkdir()
            # Similar prefix and a valid source location must not pass.
            tool.write_text("#!/bin/sh\necho 'Top.vul:4:8 E_SP_INVALID'\nexit 1\n")
            tool.chmod(0o755)
            result = subprocess.run([sys.executable, staged.__file__, "--run", tmp, "--backend", "sim",
                                     "--case", "write_input"], capture_output=True, text=True, timeout=10)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("expected E_SP_IN got status 1", result.stderr)
            self.assertIn("Top.vul:4:8 E_SP_INVALID", result.stderr)

    def test_sim_run_script_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            tool = Path(tmp) / "build/vulsimgen"
            tool.parent.mkdir()
            # Main alone passes. A failure in the generated entry point must
            # still fail the whole test, with or without a separate prebuild.
            tool.write_text(r"""#!/bin/sh
set -eu
while [ "$1" != "-o" ]; do shift; done
mkdir "$2"
printf '#!/bin/sh\necho prebuild >> "$CALLS"\n' > "$2/build.sh"
printf '#!/bin/sh\necho STAGED constants PASS\n' > "$2/Main"
printf '#!/bin/sh\necho run >> "$CALLS"\nexit 17\n' > "$2/run.sh"
chmod +x "$2/Main" "$2/run.sh"
""")
            tool.chmod(0o755)
            calls = Path(tmp) / "calls"
            for rebuild in ("0", "1"):
                calls.write_text("")
                env = dict(os.environ, CALLS=str(calls), VUL_CXX=sys.executable, VULSIM_REBUILD=rebuild)
                result = subprocess.run([sys.executable, staged.__file__, "--run", tmp, "--backend", "sim",
                                         "--case", "constants"], env=env, capture_output=True, text=True, timeout=10)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("run.sh", result.stderr)
                self.assertIn("got status 17", result.stderr)
                if rebuild == "1":
                    self.assertEqual(calls.read_text().splitlines(), ["run"])

    def test_case_output_isolation(self):
        outputs = []

        def record(times, phase, command, error=None, **kwargs):
            if "-o" in command:
                out = command[command.index("-o") + 1]
                outputs.append(out)
                out.mkdir()
                if "--release" in command:
                    (out / "top.sv").write_text("module Top(); endmodule")
            if "--Mdir" in command:
                outputs.append(command[command.index("--Mdir") + 1])
            return "STAGED constants release PASS"

        for limit in ("1", "4", "16"):
            outputs.clear()
            log = StringIO()
            with patch.dict(os.environ, VUL_REGRESSION_JOBS=limit), redirect_stdout(log), \
                    patch.object(sys, "argv", ["staged", "--case", "constants", "--case", "constants"]), \
                    patch.object(staged, "CIRCT", True), patch.object(staged, "run", record), \
                    patch.object(staged, "simulate", return_value="STAGED constants PASS"), \
                    patch.object(staged, "verilator_env", return_value={}):
                staged.main()
            self.assertIn(f"jobs={min(int(limit), 2)}", log.getvalue())
            self.assertEqual(len(outputs), len(set(outputs)))
            self.assertCountEqual([(p.parent.name, p.name) for p in outputs], 2 * (
                [("sim", "driver")] + [(b, mode) for b in ("rtl", "circt")
                                       for mode in ("driver", "release", "probe")]))
