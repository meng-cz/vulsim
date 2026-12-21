#!/usr/bin/env python3
"""Compare the intact and split MAC, including actual SV and request anchors."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FULL = os.environ.get("VUL_REGRESSION_LEVEL") == "full"
SIM = ROOT / "build/vulsimgen"
RTL = ROOT / "build/vulrtlgen"
BACKENDS = [(SIM, []), (RTL, [])]
if os.environ.get("VUL_REGRESSION_CIRCT", "1") != "0":
    BACKENDS.append((RTL, ["--circt"]))


def run(*args, error=None):
    result = subprocess.run(args, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if (result.returncode == 0) != (error is None) or (error and error not in result.stdout):
        raise AssertionError(f"{args} expected {error or 'success'}\n{result.stdout[-3000:]}")
    return result.stdout


with tempfile.TemporaryDirectory(prefix="pipeline-decomp-") as tmp:
    case, out = Path(tmp)/"case", Path(tmp)/"out"
    shutil.copytree(ROOT/"example/pipeline_decomp", case)
    source = (case/"Top.vul").read_text()

    def generate(tool, flags, error=None):
        run(tool, "-m", case/"Main.utb", "-o", out, "-f", *flags, error=error)

    for tool, flags in BACKENDS:
        for value in ("2", "-1"):
            (case/"Top.vul").write_text(source.replace("decomp=1", "decomp=" + value))
            generate(tool, flags, error="PIPELINE decomp must be 0 or 1")
        for depth, option in [(4, ""), (4, ", decomp=0"), (1, ", decomp=1"), (4, ", decomp=1")]:
            (case/"Top.vul").write_text(source.replace(", decomp=1", option))
            (case/"header.uh").write_text(f"CONFIG(LATENCY, {depth});\n")
            generate(tool, flags)
            split = depth > 1 and option == ", decomp=1"
            if tool == RTL:
                dbg = (out/"sim/top.sv.dbg").read_text()
                sv = (out/"sim/top.sv").read_text()
                products = len(re.findall(r"\s\*\s", sv))
                if split:
                    assert products > 1 and "mul tiles=" in dbg, dbg[-1500:]
                    intact = float(re.search(r"intact_delay=([\d.]+)", dbg)[1])
                    final = float(re.search(r"final_delay=([\d.]+)", dbg)[1])
                    assert final < intact
                    assert len(re.findall(r"^pipeline stage=", dbg, re.M)) == depth
                    segments = list(map(int, re.search(r"add segments=([0-9+]+)", dbg)[1].split("+")))
                    assert sum(segments) == 170 and len(segments) >= 2 and min(segments) > 0
                else:
                    assert products == 1 and "mul tiles=" not in dbg
            if split or (FULL and option):
                assert "PASS mixed MAC" in run(out/"run.sh")
        print(f"PASS {tool.name} {flags} arithmetic decomposition, default/off and latency=1")

    # The input and output anchors limit the multiplier to stages 2..4.
    # No OREG or explicit latency. Requiring both service cycles detects
    # a misplaced boundary even if the numeric value happens to match.
    (case/"Top.vul").write_text("""
REQUEST(read_pair, RESP(Int<64>) a, RESP(Int<64>) b);
REQUEST(write_product, ARG(Int<128>) z);
PIPELINE(p, decomp=1, REQUEST(read_pair, 2), REQUEST(write_product, 4)) {
    Int<64> a = 0, b = 0;
    read_pair(a, b);
    write_product(a * b);
}
""")
    (case/"Main.utb").write_text("""
#include <run.hpp>
#include <cstdlib>
TOP("Top.vul"); PROJECT(".");
GLOBAL() { unsigned cycle = 0, mask = 0; }
SERVICE(read_pair, RESP(Int<64>) a, RESP(Int<64>) b) {
    mask |= 1; a = ~Int<64>(cycle); b = cycle + 1;
}
SERVICE(write_product, ARG(Int<128>) z) {
    mask |= 2;
    if (cycle < 3 || z != ~Int<64>(cycle-2) * Int<64>(cycle-1)) std::abort();
}
SIMULATION() {
    sim_reset();
    for (cycle = 0; cycle < 64; ++cycle) {
        mask = 0;
        sim_execute();
        if (mask != (cycle < 1 ? 0u : cycle < 3 ? 1u : 3u)) std::abort();
        sim_commit();
    }
}
""")
    for tool, flags in BACKENDS:
        generate(tool, flags)
        if tool == RTL:
            dbg = (out/"sim/top.sv.dbg").read_text()
            assert "latency=4 internal_stages=3" in dbg and "mul tiles=" in dbg
        if FULL or tool == SIM:
            run(out/"run.sh")
    print("PASS arithmetic decomposition between fixed REQUEST stages")
