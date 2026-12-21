#!/usr/bin/env python3
"""Verify that released hardware runs without driver headers or ROM data files."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
LITE = os.environ.get("VUL_REGRESSION_LEVEL") == "lite"


def run(*args, cwd=ROOT, error=None):
    result = subprocess.run(args, cwd=cwd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if error is not None:
        if not result.returncode or error not in result.stdout:
            raise RuntimeError(f"expected {error!r}\n{result.stdout[-3000:]}")
    elif result.returncode:
        raise RuntimeError(result.stdout[-3000:])


def check_rom(work, name, module, resource):
    project = work / name
    shutil.copytree(ROOT / "regression" / name, project)
    generator = [ROOT / "build/vulrtlgen", "-m", project / "Main.utb", "-f"]
    driver = work / (name + "-driver")
    run(*generator, "-o", driver)
    for file in ("VulTestMain.cpp", "fixint.hpp", "common.h", "run.sh", resource):
        assert (driver / file).is_file(), file

    # Preserve the smoke test's expected bytes while exercising sparse addresses,
    # truncation, an overwritten word, comments and zero-filled holes.
    image = project / resource
    if name == "smoke":
        image.write_text("@3 ff // last\n@1 0x0_81 00 # old value\n@2 142\n")
    output = work / (name + "-release")
    backends = [[]]
    if not LITE and os.environ.get("VUL_REGRESSION_CIRCT", "1") != "0":
        backends.append(["--circt"])
    for flags in backends:
        run(*generator, "-o", output, "--release", *flags)
        files = sorted(p for p in output.rglob("*") if p.is_file())
        assert files and all(p.suffix == ".sv" for p in files), files
        assert resource not in (output / "sim/top.sv").read_text()
        # Build outside the release directory. Run inside it without any ROM file.
        obj = work / (name + ("-circt" if flags else "-native"))
        run("verilator", "--cc", "--exe", "--build", "--top-module", module, "--Mdir", obj,
            "-CFLAGS", "-std=c++20", *files, driver / "VulTestMain.cpp")
        run(obj / ("V" + module), cwd=output)
    if name == "smoke":
        for text, error in [("@4 00", "ROM address out of range"), ("gg", "Invalid ROM data")]:
            image.write_text(text)
            run(*generator, "-o", output, "-r", error=error)


with tempfile.TemporaryDirectory(prefix="rtl-release-") as directory:
    check_rom(Path(directory), "smoke", "Smoke_sim_top", "data.hex")
    if not LITE:
        check_rom(Path(directory), "conv8", "Conv8_sim_top", "kernels.hex")
    print("PASS RTL-only release and embedded ROM contents")
