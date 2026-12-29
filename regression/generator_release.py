#!/usr/bin/env python3
"""Verify that released hardware runs without driver headers or ROM data files."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from tools.cxx import verilator_env

ROOT = Path(__file__).resolve().parents[1]
LITE = os.environ.get("VUL_REGRESSION_LEVEL") == "lite"


def run(*args, cwd=ROOT, error=None, env=None):
    result = subprocess.run(args, cwd=cwd, env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if error is not None:
        if not result.returncode or error not in result.stdout:
            raise RuntimeError(f"expected {error!r}\n{result.stdout[-3000:]}")
    elif result.returncode:
        raise RuntimeError(result.stdout[-3000:])
    return result.stdout


def check_source_locations(work):
    # The primary diagnostic must not rely on .dbgmap being written.
    for name, fixture, old, new, owner in (
        ("fixed", "pipeline", "Int<16> low = mixed", "Int<16> low = missingLane", "Pipeline 'transform'"),
        ("service", "pipeline", "input.setnext<0>(x)", "input.setnext<0>(otherX)", "[service push]"),
        ("staged", "staged_pipeline", "y = b.data;", "y = uint32_t(float(b.data));", "[p.wb]"),
    ):
        project = work / name
        shutil.copytree(ROOT / "regression" / fixture, project)
        top = project / "Top.vul"
        source = top.read_text()
        assert source.count(old) == 1
        line = source.count("\n", 0, source.index(old)) + 1
        top.write_text(source.replace(old, new))
        for flags in ([], ["--release"]):
            dest = work / (name + ("-release" if flags else "-debug"))
            log = run(ROOT / "build/vulrtlgen", "-t", top, "-o", dest, *flags,
                      error=f"{top}:{line}:")
            assert owner in log and ".logic.cpp" in log and "s0clang18" in log, log[-1500:]
            if flags:
                assert not list(dest.rglob("*.dbgmap"))
                assert not list(dest.rglob("*.cpp"))
            else:
                assert f"{top}:{line}:" in (dest / "error.dbg").read_text()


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
            "-CFLAGS", "-std=c++20", *files, driver / "VulTestMain.cpp", env=verilator_env())
        run(obj / ("V" + module), cwd=output)
    if name == "smoke":
        for text, error in [("@4 00", "ROM address out of range"), ("gg", "Invalid ROM data")]:
            image.write_text(text)
            run(*generator, "-o", output, "-r", error=error)


with tempfile.TemporaryDirectory(prefix="rtl-release-") as directory:
    check_source_locations(Path(directory))
    check_rom(Path(directory), "smoke", "Smoke_sim_top", "data.hex")
    if not LITE:
        check_rom(Path(directory), "conv8", "Conv8_sim_top", "kernels.hex")
    print("PASS RTL-only release and embedded ROM contents")
