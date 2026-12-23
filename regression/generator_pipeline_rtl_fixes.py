#!/usr/bin/env python3
"""Check register subscripts, adjacent labels and RTL identifier collisions."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
LEAF = '''#pragma once
#include "header.uh"
PARAMETER(BIAS, 0);
REGISTER(sequence, uint32_t);
REGISTER(sequence_, uint32_t);
REGISTER(indices, uint32_t, dims=[COUNT]) {
    for (uint32_t i = 0; i < COUNT; ++i) indices[i] = (i * 3U + 2U) & 7U;
}
REGISTER(values, uint32_t, dims=[COUNT]) {
    for (uint32_t i = 0; i < COUNT; ++i) values[i] = 10U + i;
}
TICK_IMPL() {
    sequence.setnext(sequence.get() + 1U);
    sequence_.setnext(values[indices[sequence.get() & 7U]]);
}
QUERY(peek, uint32_t) {
    uint32_t x = values[indices[sequence.get() & 7U]];
    uint32_t adjustment = 0;
    switch (sequence.get() & 7U) {
    case 0:
    case 1:
    case 5:
        adjustment = 30U;
        break;
    case 2:
        adjustment = 80U;
        break;
    case 3:
    default:
    case 6:
        adjustment = 90U;
        break;
    }
    return x + sequence_.get() + values[2] + adjustment + BIAS;
}
'''
TOP = '''#pragma once
#include "header.uh"
CHILD_INSTANCE(Leaf, table, PARAM(BIAS)=1);
CHILD_INSTANCE(Leaf, table_, PARAM(BIAS)=2);
CHILD_INSTANCE(Leaf, result__query__, PARAM(BIAS)=3);
CHILD_INSTANCE(Leaf, table_peek__query__, PARAM(BIAS)=4);
USE_CHILD_QUERY(table, peek, first, uint32_t);
USE_CHILD_QUERY(table_, peek, second, uint32_t);
USE_CHILD_QUERY(result__query__, peek, third, uint32_t);
USE_CHILD_QUERY(table_peek__query__, peek, fourth, uint32_t);
QUERY(result, uint32_t) {
    return first() + 2U * second() + 4U * third() + 8U * fourth();
}
'''
MAIN = '''#include <run.hpp>
#include <cstdlib>
#include <cstdio>
TOP("Top.vul");
PROJECT(".");
QUERY(result, uint32_t);
SIMULATION() {
    for (uint32_t t = 0; t < 32; ++t) {
        uint32_t i = t % 8;
        uint32_t adj = i == 2 ? 80 : (i == 0 || i == 1 || i == 5 ? 30 : 90);
        uint32_t prev = t ? 10 + ((t - 1) * 3 + 2) % 8 : 0;
        uint32_t expected = 10 + (t * 3 + 2) % 8 + prev + 12 + adj;
        if (result() != expected * 15 + 49) std::exit(1);
        sim_nextcycle();
    }
    std::puts("nested register and shared label checks passed");
}
'''


def run(*cmd):
    return subprocess.run(cmd, cwd=ROOT, check=True, text=True, stdout=subprocess.PIPE).stdout


def verify_names(out, release):
    top = out / "sim/top.sv"
    leaf = out / "sim/top/table.sv"
    for file, original in [(top, "table"), (top, "result__query__"),
                           (top, "table_peek__query__"), (leaf, "sequence")]:
        rtl = file.read_text()
        renamed = "__vul_sv_" + original
        if f"// VUL_SV_NAME {original} {renamed}\n" not in rtl:
            raise RuntimeError(f"missing name map for {file} {original}")
        if not release:
            traces = Path(str(file) + ".signals").read_text().splitlines()
            record = next((line for line in traces if line.startswith(renamed + " ")), "")
            if ".vul" not in record:
                raise RuntimeError(f"missing source trace for {renamed}")
            # RTLzz may attach additional, distinct read/write locations.
            fields = shlex.split(record)[3:]
            locations = list(zip(fields[::3], fields[1::3], fields[2::3]))
            if len(locations) != len(set(locations)):
                raise RuntimeError(f"duplicate source location for {renamed}")
            if original in ("table", "sequence") and not any(
                    line.startswith(original + " ") and ".vul" in line for line in traces):
                raise RuntimeError(f"missing source alias for {original}")
    if " table_ (" not in top.read_text() or " sequence_;" not in leaf.read_text():
        raise RuntimeError("legitimate identifiers changed")


def main():
    with tempfile.TemporaryDirectory(prefix="vul-rtl-fixes-") as temp:
        work = Path(temp)
        for file, text in {"header.uh": "CONFIG(COUNT, 8);\n", "Leaf.vul": LEAF,
                           "Top.vul": TOP, "Main.utb": MAIN}.items():
            (work / file).write_text(text)
        backends = [("sim", "vulsimgen", []), ("native", "vulrtlgen", [])]
        if os.environ.get("VUL_REGRESSION_CIRCT", "1") != "0":
            backends.append(("circt", "vulrtlgen", ["--circt"]))
        for name, tool, flags in backends:
            out = work / name
            run(BUILD / tool, "-m", work / "Main.utb", "-o", out, *flags)
            if "shared label checks passed" not in run(out / "run.sh"):
                raise RuntimeError(f"{name} failed self-check")
            if name != "sim":
                verify_names(out, False)
                release = work / (name + "-release")
                run(BUILD / tool, "-m", work / "Main.utb", "-o", release, "--release", *flags)
                verify_names(release, True)
                run("verilator", "--lint-only", "--top-module", "Top_sim_top",
                    *sorted(release.rglob("*.sv")))
            print(f"PASS {name} nested indices, shared labels, names")


if __name__ == "__main__":
    main()
