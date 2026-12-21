#!/usr/bin/env python3
"""Exercise alternate generator entry points without another Verilator build."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def generate(tool, out, *args, error=None):
    result = subprocess.run([ROOT / "build" / tool, *args, "-o", out], cwd=ROOT,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if error is not None:
        if not result.returncode or error not in result.stdout:
            raise AssertionError(f"{tool}: expected {error!r}\n{result.stdout[-4000:]}")
    elif result.returncode:
        raise RuntimeError(f"{tool} {args}: exit {result.returncode}\n{result.stdout[-4000:]}")
    return result.stdout


def check_headers(base):
    project = base / "headers"
    header = project / "header"
    (header / "types").mkdir(parents=True)
    (header / "entry.uh").write_text('#include "types/word.uh"\nSTRUCT(Packet) { Word data; };\n')
    word = header / "types/word.uh"
    word.write_text("CONFIG(W, 13); ALIAS(Word, Int<W>);\n")
    (project / "Top.vul").write_text("""
INTERFACE() { QUERY(result, Word); }
USE_VERSION(chosen);
VERSION(other) { QUERY(result, Word) { return 0; } }
VERSION(chosen) {
    REGISTER(saved, Packet) { saved.data = 4097; }
    QUERY(result, Word) { return saved.get().data; }
}
""")
    main = project / "Main.utb"
    main.write_text('TOP("Top.vul"); PROJECT("."); QUERY(result, Word); SIMULATION() {}\n')
    for tool in ("vulsimgen", "vulrtlgen"):
        generate(tool, base / tool, "-m", main)
    if "4097" not in (base / "vulsimgen/sim/top.impl.hpp").read_text():
        raise AssertionError("wrong implementation version")

    # Distinguish a cycle from the conflicting single-header layout.
    word.write_text('#include "../entry.uh"\n')
    for tool in ("vulsimgen", "vulrtlgen"):
        generate(tool, base / (tool + "-cycle"), "-m", main, error="Cycle detected in header include graph")
    (project / "header.uh").write_text("#pragma once\n")
    for tool in ("vulsimgen", "vulrtlgen"):
        generate(tool, base / (tool + "-conflict"), "-m", main, error="Both header directory and single-header")


with tempfile.TemporaryDirectory(prefix="vul-smoke-") as tmp:
    base = Path(tmp)
    check_headers(base)
    # Two-dimensional child coordinates, relative connections and wildcard aliases.
    trace = base / "trace"
    generate("vulsimgen", trace, "-m", "regression/array/Main.utb", "--trace", "top::mesh[*][*].sum")
    mesh = (trace / "sim/top/mesh.impl.hpp").read_text()
    if "trace_record(" not in mesh or "top.mesh[3][3]" not in mesh:
        raise AssertionError("missing trace instrumentation on the child array")

    # Handshakes, service priority, forwarded requests and cross-module scheduling.
    dma = base / "dma"
    generate("vulsimgen", dma, "-m", "regression/dma2/Main.utb")
    if not (dma / "sim/top.impl.hpp").is_file() or not (dma / "run.sh").is_file():
        raise AssertionError("incomplete DMA simulation")

    release = base / "release"
    log = generate("vulrtlgen", release, "-t", "example/component_relay/Top.vul",
                   "--component-lib", "example-component", "--release")
    relay = "components/OffsetRelay/rtl/OffsetRelay.sv"
    if (not (release / relay).is_file() or relay not in log or "+incdir+components/OffsetRelay" not in log
            or "OffsetRelay" not in (release / "top.sv").read_text()):
        raise AssertionError("missing component in the released RTL")
    sources = [p for p in release.rglob("*") if p.is_file()]
    for file in sources:
        if file.suffix not in (".sv", ".svh", ".vh"):
            raise AssertionError(f"unexpected release file {file}")
    subprocess.run(["verilator", "--lint-only", "--top-module", "Top_top", "+incdir+components/OffsetRelay",
                    *(file for file in sources if file.suffix == ".sv")], cwd=release, check=True)
    print("Smoke generation passed: headers, versions, array traces, DMA scheduling and component release")
