#!/usr/bin/env python3
"""Exercise deployed profiles, both CLI spellings, diagnostics and the actual scheduled RTL."""
from pathlib import Path
import json
import math
import os
import re
import shutil
import subprocess
import tempfile

from tools.cxx import compiler_env
from tools.parallel import job_limit

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
PROFILE = "pipeline-delays.json"
FULL = os.environ.get("VUL_REGRESSION_LEVEL") == "full"
CIRCT = os.environ.get("VUL_REGRESSION_CIRCT", "1") != "0"


def run(*args, error=None):
    result = subprocess.run(args, cwd=work, env=compiler_env(), stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    if (result.returncode == 0) != (error is None) or (error and error not in result.stdout):
        raise AssertionError(f"{args} expected {error or 'success'}\n{result.stdout[-2000:]}")
    return result.stdout


def generate(tool, *flags, error=None, output=None):
    run(tool, "-m", case/"Main.utb", "-l", tool.parent/"vullib", "-f", "-o", output or out,
        *flags, error=error)


def report():
    return (out/"sim/top.sv.dbg").read_text()


def profile(operations, ratio=0.05):
    path.write_text(json.dumps({"version": 1, "timing_relaxation_ratio": ratio,
                                "default": {}, "operations": operations}))


with tempfile.TemporaryDirectory(prefix="vul-delays-") as tmp:
    work = Path(tmp)
    out = work/"out"
    case = work/"mac"
    shutil.copytree(ROOT/"example/pipeline_decomp", case)
    directory = work/"custom timing"
    directory.mkdir()
    path = directory/PROFILE
    rtl = BUILD/"vulrtlgen"
    source = (ROOT/"config"/PROFILE).read_bytes()
    for root in [BUILD, BUILD/"install"]:
        assert (root/"config"/PROFILE).read_bytes() == source
        for tool in ("vulrtlgen", "vulsimgen"):
            assert "-d, --config-dir" in run(root/tool, "--help")
    # Check from a foreign working directory, including the packaged binary.
    generate(BUILD/"install/vulrtlgen")
    assert str(BUILD/"install/config"/PROFILE) in report() and "mul tiles=" in report()
    generate(rtl)
    assert str(BUILD/"config"/PROFILE) in report()

    marker = out/"keep"
    marker.touch()
    generate(rtl, "-d", directory, error=PROFILE)
    for tool in [rtl, BUILD/"vulsimgen"]:
        generate(tool, "-d", work/"missing", error="config-dir")
        generate(tool, "--config-dir", directory, output=directory, error="contains the configuration")
    for body, msg in [
        ('"default": {}, "operations": {"Multiply": {"base": -1}}', "non-negative"),
        ('"default": {"per_level": "inf"}', "non-negative"),
        ('"default": {"per_level": "nan"}', "non-negative"),
        ('"default": {"per_bit": "1ns"}', "non-negative"),
        ('"default": {"per_bitt": 1}', "unknown delay coefficient"),
        ('"default": {}, "operations": {"NoSuchOp": {}}', "unknown operation"),
        ('"default": {}, "operations": {"Add": {}, "Add": {}}', "duplicate key 'Add'"),
        ('"default": {}, "default": {}', "duplicate key 'default'"),
        ('"operations": {"Add": {}}', "missing rule"),
        ('"default": {"base": {}}', "non-negative"),
    ]:
        path.write_text('{"version": 1, ' + body + '}')
        generate(rtl, "-d", directory, error=msg)
    profile({}, -0.1)
    generate(rtl, "-d", directory, error="timing_relaxation_ratio")
    for text, msg in [('{"version": 2}', "version"), ('[]', "arrays"), ("{broken", PROFILE)]:
        path.write_text(text)
        generate(rtl, "--config-dir", directory, error=msg)
    assert marker.exists()
    # Simulation reserves the directory but does not interpret the RTL profile.
    for opt in ["-d", "--config-dir"]:
        generate(BUILD/"vulsimgen", opt, directory)
    if FULL:
        assert "PASS mixed MAC" in run(out/"run.sh")

    # The packaged profile explicitly lists every operation, even without the fallback.
    document = json.loads(source)
    del document["default"]
    path.write_text(json.dumps(document))
    generate(rtl, "-d", directory)
    assert "mul tiles=" in report()

    # Uniform-cost multiply makes each partial product as expensive as the original.
    profile({"Multiply": {"base": 9}}, 0.2)
    for flags in [[]] + ([["--circt"]] if CIRCT else []):
        generate(rtl, "--config-dir", directory, "-j", str(min(2, job_limit())), *flags)
        dbg = report()
        assert "intact_delay=9.000000 rewrites=0" in dbg, dbg[-1000:]
        assert "allowed_delay=10.800000 final_delay=9.000000" in dbg
        assert len(re.findall(r"\s\*\s", (out/"sim/top.sv").read_text())) == 1
        if FULL:
            assert "PASS mixed MAC" in run(out/"run.sh")

    # Independently reproduce the original width model. This particular DAG
    # needs unequal carry segments to share a stage with the reduction tree.
    profile({
        "Multiply": {"minimum": 1, "per_root_product": 0.09375},
        "Add": {"minimum": 0.25, "per_bit": 0.015625},
        "AddCarry": {"minimum": 0.25, "per_bit": 0.015625},
    })
    generate(rtl, "-d", directory)
    dbg = report()
    segments = list(map(int, re.search(r"add segments=([0-9+]+)", dbg)[1].split("+")))
    assert sum(segments) == 170 and max(segments) - min(segments) > 1
    assert math.isclose(float(re.search(r"intact_delay=([\d.]+)", dbg)[1]), 3*math.sqrt(97*73)/32, abs_tol=1e-6)
    # No decomposition: estimate the same original widths under the same model.
    top = case/"Top.vul"
    top.write_text(top.read_text().replace("decomp=1", "decomp=0"))
    generate(rtl, "-d", directory)
    assert "mul tiles=" not in report()
    assert math.isclose(float(re.search(r"baseline_delay=([\d.]+)", report())[1]),
                        3*math.sqrt(97*73)/32, abs_tol=1e-6)
    print("PASS JSON delay profiles, packaging, scheduling, simulation and validation")
