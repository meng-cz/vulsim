#!/usr/bin/env python3
"""Cross-domain visibility, wiring diagnostics and non-release failure checks."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
LITE = os.getenv("VUL_REGRESSION_LEVEL") == "lite"
BACKENDS = {"sim": ["build/vulsimgen"], "rtl": ["build/vulrtlgen"]}
if os.getenv("VUL_REGRESSION_CIRCT", "1") != "0":
    BACKENDS["circt"] = ["build/vulrtlgen", "--circt"]


def run(args, failure="", cwd=ROOT, **env):
    result = subprocess.run(args, cwd=cwd, env={**os.environ, **env},
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if (result.returncode != 0) != bool(failure) or failure not in result.stdout:
        raise AssertionError(f"{args} returned {result.returncode}, expected {failure!r}\n"
                             f"{result.stdout[-2000:]}")
    return result.stdout


def wiring(case):
    top = case / "Top.vul"
    leaf = case / "Leaf.vul"
    main = case / "Main.utb"
    main.write_text('TOP("Top.vul"); PROJECT("."); SIMULATION() { sim_nextcycle(); }')
    link = """CHILD_INSTANCE(Leaf, u, clock_div=2);
ASYNCQUEUE(q, uint32_t, 3, deq=rx);
CONNECT_ASYNCQUEUE(u.tx, q.enq);
"""
    endpoint = "ASYNCENQ(tx, type=uint32_t);"
    local = "ASYNCQUEUE(q, uint32_t, 1, enq=tx, deq=rx);\n"
    cases = [
        ("CHILD_INSTANCE(Leaf, u, clock_div=0);", endpoint, "clock_div"),
        ("CHILD_INSTANCE(Leaf, u, clock_div=-2);", endpoint, "clock_div"),
        ("CHILD_INSTANCE(Leaf, u, clock_div=3, clock_phase=-1);", endpoint, "clock_phase"),
        ("CHILD_INSTANCE(Leaf, u, clock_div=3, clock_phase=3);", endpoint, "clock_phase"),
        ("CHILD_INSTANCE(Leaf, u, clock_phase=1);", endpoint, "clock_phase"),
        ("CHILD_INSTANCE(Leaf, u, clock_div=4294967296);", endpoint, "clock_div"),
        (link, "REQUEST(ordinary);", "permits only QUERY"),
        (link.replace("clock_div=2", "clock_domain=io"), "REQUEST(ordinary);", "permits only QUERY"),
        (link.replace("clock_div=2", "clock_domain=3.5"), endpoint, "clock_domain"),
        (link, "SERVICE(ordinary) {}", "permits only QUERY"),
        (link, "ASYNCENQ(tx, type=uint8_t);", "ASYNC type mismatch"),
        ("STRUCT(Data) { uint32_t x; }; " + link.replace("uint32_t", "Data"),
         "STRUCT(Data) { uint8_t x; }; ASYNCENQ(tx, type=Data);", "must be shared"),
        (link, "ASYNCENQ(tx, width=2);", "ASYNC width mismatch"),
        (link, "ASYNCDEQ(tx);", "ASYNC direction mismatch"),
        (link, "ASYNCENQ(other);", "Unknown child ASYNC port"),
        (link + "CONNECT_ASYNCQUEUE(u.tx, q.enq);", endpoint, "already connected"),
        (link + "ASYNCQUEUE(b, uint32_t, 2, deq=take); CONNECT_ASYNCQUEUE(u.tx, b.enq);",
         endpoint, "Duplicate ASYNC port"),
        (link.replace("deq=rx", "enq=put,deq=rx"), endpoint, "already connected"),
        (link.replace("deq=rx", "deq_width=2"), endpoint, "Unconnected ASYNCQUEUE"),
        ("CHILD_INSTANCE(Leaf, u);", endpoint, "Unconnected child ASYNC port"),
        (endpoint, "", "Unbound ASYNC port"),
        (local.replace("1,", "0,"), "", "out of range"),
        (local.replace("enq=tx", "enq=tx,enq_width=256"), "", "out of range"),
        (local + "TICK_IMPL() { q.clear(); }", "", "connection-only"),
        (local + "TICK_IMPL() { q.reset(); }", "", "connection-only"),
        (local + "QUERY(side, uint8_t) { tx.enq(0); return 0; }", "", "side effect"),
        (local + "TICK_IMPL() { tx.reset(); }", "", "Invalid ASYNC method"),
        (local + "TICK_IMPL() { rx.enq(0); }", "", "Invalid ASYNC method"),
        (local + "QUERY(side, uint32_t) { return rx.deq(); }", "", "side effect"),
        (link, endpoint + " CHILD_INSTANCE(Other, c); CONNECT_ASYNCQUEUE(c.tx,tx);"
               " TICK_IMPL() { tx.enq(1); }", "Forwarded ASYNC"),
    ]
    for design, child, message in cases:
        top.write_text(design)
        leaf.write_text(child)
        for mode in ("sim", "rtl"):
            run([*BACKENDS[mode], "-m", main, "-f", "-o", case / "bad"], message)
    print(f"ASYNCQUEUE wiring diagnostics passed ({len(cases)} designs)")


def check_failures(case):
    # One generated executable per backend exercises several independent errors.
    (case / "Top.vul").write_text("""
ASYNCQUEUE(q, uint32_t, 1, enq=tx, deq=rx);
SERVICE(issue, ARG(uint8_t) kind) {
    if (kind == 1) { uint32_t x = rx.deq(); }
    if (kind == 2) { tx.enq(1); tx.enq(2); }
    if (kind == 3) tx.enq(1, 2);
    if (kind == 4) tx.enq(1);
    if (kind == 5) { uint32_t a = rx.deq(); uint32_t b = rx.deq(); }
}
""")
    main = case / "Main.utb"
    main.write_text("""
#include <cstdlib>
#include <run.hpp>
TOP("Top.vul");
PROJECT(".");
REQUEST(issue, ARG(uint8_t) kind);
SIMULATION() {
    const char *mode = std::getenv("VUL_BAD_ASYNC");
    uint8_t kind = mode ? std::atoi(mode) : 0;
    if (kind >= 4) { issue(4); sim_nextcycle(); }
    issue(kind);
    sim_nextcycle();
}
""")
    for mode, tool in BACKENDS.items():
        if LITE and mode == "circt":
            continue
        out = case / mode
        run([*tool, "-m", main, "-o", out, "-f"])
        run([out / "run.sh"])
        exe = out / ("Main" if mode == "sim" else "obj_dir/VTop_sim_top")
        for kind in range(1, 6):
            run([exe], "ASYNCQUEUE invalid", cwd=out, VUL_BAD_ASYNC=str(kind))
        print(f"{mode} invalid transfers detected")


with tempfile.TemporaryDirectory(prefix="vul-async-") as tmp:
    directory = Path(tmp)
    wiring(directory)
    check_failures(directory)
    main = ROOT / "example/asyncqueue/Main.utb"
    for mode, tool in BACKENDS.items():
        out = directory / mode
        run([*tool, "-m", main, "-o", out, "-f"])
        if "ASYNCQUEUE passed" not in run([out / "run.sh"]):
            raise AssertionError(f"{mode} did not finish")
        if mode != "sim":
            top = (out / "sim/top.sv").read_text()
            assert top.count("VulClockDivider #") == 2
            run([*tool, "-r", "-m", main, "-o", out, "-f"])
            assert "invalid call" not in (out / "sim/top.sv").read_text()
            assert ".Check(1'b1)" not in (out / "sim/top.sv").read_text()
        print(f"{mode} nested clock domains passed")

        # Both endpoints run while the queue's declaring module is stopped.
        cdc = ROOT / "example/cdc/Main.utb"
        run([*tool, "-m", cdc, "-o", out, "-f"])
        if "independent CDC passed" not in run([out / "run.sh"]):
            raise AssertionError(f"{mode} CDC did not finish")
        if mode == "sim":
            assert "__vul_async_q_stream.commit(" in (out / "sim.decl.hpp").read_text()
            assert "__vul_async_q_stream.commit(" not in (out / "sim/top/link.impl.hpp").read_text()
        else:
            top = (out / "sim/top.sv").read_text()
            assert "input wire clk_io" in top and "input wire clk_cpu" in top
            assert "VulCdcQueue #" in (out / "sim/top/link.sv").read_text()
            if not LITE:
                run([*tool, "-r", "-t", cdc.parent / "Top.vul", "-o", out, "-f"])
                opts = ["verilator", "--lint-only", "--top-module", "Top_top"]
                run([*opts, *sorted(out.rglob("*.sv"))])
        print(f"{mode} independent CDC passed")
