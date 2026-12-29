#!/usr/bin/env python3
"""Exercise STAGED_PIPELINE timing, callback order, visibility and diagnostics."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from generator_trace import check_timeline
from tools.cxx import compiler, verilator_env

ROOT = Path(__file__).resolve().parents[1]
CASES = ROOT / "regression/staged_pipeline_cases"
LITE = os.getenv("VUL_REGRESSION_LEVEL") == "lite"
CIRCT = os.getenv("VUL_REGRESSION_CIRCT") != "0"
POSITIVE = {
    "direct": ROOT / "regression/staged_pipeline",
    "registered": ROOT / "example/staged_pipeline",
    **{main.parent.name: main.parent for main in sorted(CASES.glob("*/Main.utb"))},
}

# Every mutation has a separately executed positive counterpart. Keep the faulty
# line in real context, including fields, request signatures and neighbouring stages.
MUTATIONS = [
    ("before_first", "POS", "STAGE(fetch)", "PIPEVAR(z, bool); STAGE(fetch)"),
    ("after_last", "POS", "y = b.data;\n    }", "y = b.data;\n    } PIPEVAR(z, bool);"),
    ("inside_stage", "POS", "a_tag = x;", "if (x) { PIPEVAR(z, bool); } a_tag = x;"),
    ("duplicate", "NAME", "PIPEVAR(a_data,", "PIPEVAR(a_tag,"),
    ("adjacent_clash", "NAME", "PIPEVAR(b,", "PIPEVAR(a_tag,"),
    ("skip_stage", "SCOPE", "y = b.data;", "y = a_data;"),
    ("skip_ireg", "SCOPE", "y = product;", "y = x;", "registered"),
    ("early_oreg", "SCOPE", "a_tag = x;", "a_tag = x; y = x;"),
    ("write_input", "IN", "b.tag = a_tag;", "a_tag = 0U; b.tag = a_tag;"),
    ("in_as_resp", "IN", "if (!read_data(value)) value = 42U;\n    }\n"
     "    PIPEVAR(value, uint32_t);\n    STAGE(copy) { y = value;",
     "value = 42U; } PIPEVAR(value, uint32_t); STAGE(copy) { read_data(value); y = value;",
     "resp_fallback"),
    ("read_output", "OUT", "a_data = x", "a_data = a_tag"),
    ("compound", "OUT", "a_tag = x;", "a_tag += x;"),
    ("out_as_arg", "OUT", "observe(a_tag,", "observe(b.tag,"),
    ("alias", "ESCAPE", "a_tag = x;", "auto &alias = a_tag; alias = x;"),
    ("missing_leaf", "DEF", "b.tag = a_tag;", "if (a_tag != 3U) b.tag = a_tag;"),
    ("early_return", "DEF", "a_tag = x;", "if (x == 2U) return; a_tag = x;"),
    ("flush_missing", "DEF", "ex.flush();", "ex.flush(); return;"),
    ("failed_resp", "DEF", "if (!read_data(value)) value = 42U;", "read_data(value);", "resp_fallback"),
    ("missing_oreg", "DEF", "y = b.data;", "if (b.tag) y = b.data;"),
    ("wrong_control", "CONTROL", "ex.flush();", "fetch.flush();"),
    ("external_stage", "CONTROL", "QUERY(valid_out,", "TICK_IMPL() { fetch.stall(); }\nQUERY(valid_out,"),
    ("duplicate_port", "PORT", "note(fetch.isstalled());", "note(false); note(true);"),
    ("overlap_port", "PORT", "else readRow(false, word);", "if (x > 1U) readRow(false, word);", "alternatives"),
    ("cross_stage_port", "PORT", "STAGE(issue)", "STAGE(other) { uint32_t data; input(data); } STAGE(issue)", "alternatives"),
    ("unknown_gate", "CONTROL", "if constexpr (disable)", "if constexpr (unknown)", "alternatives"),
    ("runtime_gate", "CONTROL", "if constexpr (gate) { if (pause)", "if constexpr (pause) { if (pause)", "alternatives"),
    ("lambda_double", "PORT", "if (x & 1U) apply();", "apply(); apply();", "ordering"),
    ("loop_port", "PORT", "note(fetch.isstalled());", "for (unsigned i=0; i<2; ++i) note(false);"),
    ("wrong_slot", "DEF", "if (!ok[1]) r.a[1] = 3U;", "if (!ok[0]) r.a[1] = 3U;", "handshakes"),
    ("clobber_slot", "DEF", "auto ok = fetch(r.a);", "auto ok = fetch(r.a); ok[1] = true;", "handshakes"),
    ("state_element", "CONTROL", "auto ok = fetch(r.a);",
     "STATE(q, Rec); q.get().a[0] = 1U; auto ok = fetch(r.a);", "handshakes"),
    ("late_state", "POS", "ex.flush();", "ex.flush(); STATE(late, bool);"),
    ("outside", "POS", "REQUEST(note,", "PIPEVAR(z, bool); REQUEST(note,"),
    ("inside_tick", "POS", "QUERY(valid_out,", "TICK_IMPL() { PIPEVAR(z, bool); }\nQUERY(valid_out,"),
    ("shadow", "NAME", "b.tag = a_tag;", "uint32_t a_tag = 0; b.tag = a_tag;"),
    ("cross_state", "SCOPE", "y = b.data;", "y = age.get();"),
    ("reset_item", "SCOPE", "age = 7U;", "age = a_tag;"),
    ("reset_call", "SCOPE", "IREG(x, uint32_t)", "IREG(x, uint32_t) { sink(0U); }", "registered"),
    ("field_write", "IN", "y = b.data;", "b.tag++; y = b.data;"),
    ("bit_write", "IN", "if (x & 1U)", "z.at<0>() = true; if (x & 1U)", "endpoints"),
    ("field_compound", "OUT", "b.tag = a_tag;", "b.tag += a_tag;"),
    ("address", "ESCAPE", "b.tag = a_tag;", "auto ptr = &a_tag; b.tag = *ptr;"),
    ("chain", "OUT", "a_tag = x;", "x = (a_tag = x);"),
    ("unknown_alias", "ESCAPE", "b.tag = a_tag;", "unknown(a_tag); b.tag = a_tag;"),
    ("failed_after_write", "DEF", "if (!read_data(value)) value = 42U;",
     "value = 42U; read_data(value);", "resp_fallback"),
    ("duplicate_state_write", "PORT", "age.setnext(", "age.setnext(0U); age.setnext("),
    ("unguarded_push", "ENTRY", "ready=scale.can_push()", "ready=true", "registered"),
    ("switch_entry", "ENTRY", "if (ok) slow.pushnext(value);", "slow.pushnext(value);", "ingress"),
    ("shadowed_ready", "ENTRY", "if (ok) slow.pushnext(value);",
     "{ bool flag = true; bool &ok = flag; if (ok) slow.pushnext(value); }", "ingress"),
    ("double_push", "ENTRY", "if (ok) slow.pushnext(value);",
     "if (ok) { for (unsigned i = 0; i < 2; ++i) slow.pushnext(value); }", "ingress"),
    ("ternary_push", "ENTRY", "ready=scale.can_push()",
     "ready=scale.can_push() || scale.can_push() ? true : true", "registered"),
    ("disjunct_push", "ENTRY", "ready=scale.can_push()", "ready=scale.can_push() || true", "registered"),
    ("many_pushers", "ENTRY", "QUERY(count,",
     "TICK_IMPL() { if (scale.can_push()) scale.pushnext(4U); }\nQUERY(count,", "registered"),
    ("bypass_ireg", "ENTRY", "scale.pushnext(data);", "x.setnext(data);", "registered"),
    ("drive_ovalid", "OUT", "QUERY(valid_out,", "TICK_IMPL() { ov.setnext(true); }\nQUERY(valid_out,"),
    ("drive_resp", "OUT", "QUERY(valid_out,", "TICK_IMPL() { pop(y); }\nQUERY(valid_out,"),
    ("consume_direct", "ENTRY", "QUERY(valid_out,", "TICK_IMPL() { p.pushnext(); }\nQUERY(valid_out,"),
]


def write_cases(root):
    cases = {}
    for name, directory in POSITIVE.items():
        path = root / name
        shutil.copytree(directory, path)
        cases[name] = None
    for name, error, before, after, *base in MUTATIONS:
        path = root / name
        shutil.copytree(root / (base[0] if base else "direct"), path)
        top = path / "Top.vul"
        source = top.read_text()
        assert source.count(before) == 1, (name, before)
        top.write_text(source.replace(before, after))
        cases[name] = "E_SP_" + error

    def negative(name, error, top, main="", arbiter="", setup=""):
        path = root / name
        path.mkdir()
        (path / "header.uh").write_text("#pragma once\n#include <defhelper.hpp>\n")
        (path / "Top.vul").write_text('#include "header.uh"\n' + top)
        if arbiter:
            (path / "Arbiter.vul").write_text('#include "header.uh"\n' + arbiter)
        (path / "Main.utb").write_text('#include <run.hpp>\nTOP("Top.vul");\nPROJECT(".");\n'
                                       + main + '\nSIMULATION() { ' + setup + ' sim_nextcycle(); }\n')
        cases[name] = "E_SP_" + error

    negative("mixed_args", "IN", """
REQUEST(mix, ARG(uint32_t) x, RESP(uint32_t) y);
STAGED_PIPELINE(p) {
    STAGE(a) { value = 4U; }
    PIPEVAR(value, uint32_t);
    STAGE(b) { mix(value, value); }
}
""", "SERVICE(mix, ARG(uint32_t) x, RESP(uint32_t) y) { y = x; }")

    negative("unbound_driver", "PORT", """
REQUEST(send);
STAGED_PIPELINE(p) { STAGE(once) { send(); } }
SERVICE(peer) { send(); }
""", "SERVICE(send) {}")

    services = """
WIRE(taken, bool) { taken = false; }
SERVICE(offer0, priority=20, ready=!taken) { taken = true; }
SERVICE(offer1, priority=10, ready=!taken) { taken = true; }
"""
    ports = """
CHILD_INSTANCE(Arbiter, arb);
USE_CHILD_SERVICE(arb, offer0, high);
USE_CHILD_SERVICE(arb, offer1, low);
"""
    negative("priority_inversion", "ORDER", ports + """
STAGED_PIPELINE(p) { STAGE(a) { low(); high(); } }
""", arbiter=services)

    def conflict(name, code, young, old="if (!low()) old.stall();", arbiter=services):
        negative(name, code, ports + """
STAGED_PIPELINE(p) {
    STAGE(source) {}
    STAGE(young) { """ + young + """ }
    STAGE(old) { """ + old + """ }
    STAGE(done) {}
}
""", arbiter=arbiter)

    # All cases violate service priority. A true combinational cycle also
    # needs a path from the low-priority result back to the winning offer.
    conflict("order", "ORDER", "high();")
    conflict("cycle", "CYCLE", "if (!young.isstalled()) high();")
    conflict("cycle_brace", "CYCLE", "bool blocked{young.isstalled()}; if (!blocked) high();")
    conflict("cycle_overwrite", "ORDER",
             "bool blocked = young.isstalled(); blocked = false; if (!blocked) high();")
    conflict("stall_cycle", "CYCLE", "if (young.isstalled()) young.stall(); high();")
    conflict("kill_cycle", "CYCLE", "high();", "if (low()) old.flush();")
    conflict("resp_cycle", "CYCLE", "if (!young.isstalled()) high();",
             "bool ok; low(ok); if (!ok) old.stall();",
             services.replace("priority=10, ready=!taken) { taken = true;",
                              "priority=10, RESP(bool) ok) { ok = !taken;"))
    # The predicate is unconditional in both versions. Only consuming the
    # argument in the reservation logic closes the signal path.
    for used in (False, True):
        write = "blocked" if used else "true"
        conflict("arg_cycle" if used else "unused_arg", "CYCLE" if used else "ORDER",
                 "high(young.isstalled());",
                 arbiter=services.replace("priority=20, ready=!taken) { taken = true;",
                                          "priority=20, ARG(bool) blocked) { taken = " + write + ";"))

    negative("immediate_push", "ORDER", """
REQUEST(wait_for_ack, handshake=true);
STAGED_PIPELINE(p, IREG(x, uint32_t)) {
    STAGE(s) { if (!wait_for_ack()) s.stall(); }
}
SERVICE(issue, ready=p.can_push(), ARG(uint32_t) item) { p.pushnext(item); }
""", """REQUEST(issue, handshake=true, ARG(uint32_t) item);
SERVICE(wait_for_ack, ready=true) {}""", setup="issue(1U);")

    (root / "cases.tsv").write_text("case\texpected\n" + "".join(
        f"{name}\t{code or 'PASS'}\n" for name, code in cases.items()))
    return cases


def run(command, error=None, cwd=ROOT, env=None):
    result = subprocess.run(command, cwd=cwd, env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if error:
        matched = (result.returncode > 0 and error in result.stdout
                   and re.search(r"\.vul(?::| Line )\d+:\d+", result.stdout))
    else:
        matched = result.returncode == 0
    if not matched:
        raise AssertionError(f"{command} expected {error or 'success'} got status {result.returncode}\n"
                             + result.stdout[-3000:])
    return result.stdout


def direct_trace():
    # First reset after t=2, then run the full sequence. Control signals and
    # transaction attempts describe execution. Registers show committed state.
    cycles = [0, 1, 2, *range(8)]
    signals = {}

    def pulses(name, active):
        signals["top." + name] = (1, [int(t in active) for t in cycles])

    def words(name, values):
        signals["top." + name] = (32, [values[t] for t in cycles])

    def stage(name, present, fire, blocked=(), stop=(), flush=(), kill=()):
        prefix = "p." + name + "."
        pulses(prefix + "present", present)
        pulses(prefix + "kill", kill)
        pulses(prefix + "eval", set(present) - set(kill))
        pulses(prefix + "blocked", blocked)
        pulses(prefix + "stop", stop)
        pulses(prefix + "flush", flush)
        pulses(prefix + "fire", fire)

    stage("fetch", range(8), (0, 1, 4), blocked=(2, 3), stop=(3, 5, 6, 7), kill=(2,))
    stage("ex", range(1, 6), (1, 4, 5), blocked=(2, 3), flush=(2,))
    stage("wb", range(2, 7), (4, 5, 6), stop=(2, 3))
    pulses("pop.__call__", (0, 1, 4, 5, 6, 7))
    pulses("pop.__return__", (0, 1, 4))
    pulses("sink.__call__", range(2, 7))
    pulses("sink.__return__", (4, 5, 6))
    pulses("p.ex.valid", range(5))
    pulses("p.wb.valid", range(1, 6))
    pulses("ov", (4, 5, 6))
    words("p.ex.state.age", (7, 7, 8, 9, 7, 7, 7, 7))
    words("p.fetch.out.a_tag", (1, 2, 2, 2, 3, 3, 3, 3))
    words("p.ex.out.b.tag", (0, 1, 1, 1, 2, 3, 3, 3))
    words("y", (0, 0, 0, 0, 17, 29, 37, 37))
    return signals


def check(case, out, tool, backend, error, quick):
    flags = ["--circt"] if backend == "circt" else []
    trace = direct_trace() if backend == "sim" and case.name == "direct" else {}
    if trace:
        flags += ["--trace", ",".join(trace)]
    run([tool, *flags, "-m", case / "Main.utb", "-o", out, "-f"], error)
    status = error or "generated"
    if not error and (not quick or backend == "sim" or case.name == "registered"):
        log = run([out / "run.sh"], cwd=out, env=dict(os.environ, VUL_CXX=compiler()))
        status = next((line for line in log.splitlines() if line.startswith(f"STAGED {case.name} PASS")), "")
        if not status:
            raise AssertionError(log)
        status = status.replace(f"STAGED {case.name} PASS", "simulated", 1)
        if trace:
            check_timeline(out / "trace.vcd", trace)
    if backend != "sim" and (not quick or case.name == "registered"):
        # A hardware caller can wait for the combinational ready signal. Only
        # TestMain would require the answer before its callbacks are evaluated.
        release_error = None if case.name == "immediate_push" else error
        run([tool, *flags, "-t", case / "Top.vul", "--release", "-o", out, "-f"], release_error)
        release_status = release_error or "generated"
        if not release_error:
            generated = [p for p in out.rglob("*") if p.is_file()]
            assert generated and all(p.suffix in (".sv", ".v") for p in generated), generated
            top = re.search(r"^module\s+(\w+)\s*\(", (out / "top.sv").read_text(), re.MULTILINE)
            assert top, "Missing release top module"
            run(["verilator", "--lint-only", "--top-module", top[1], *sorted(generated)])
            # Exercise the final release RTL independently of TestMain.
            probe = case / "ReleaseProbe.sv"
            if probe.is_file():
                obj = out.parent / f"probe-{case.name}-{backend}"
                run(["verilator", "--binary", "--timing", "-j", "1", "--Mdir", obj,
                     "--top-module", "ReleaseProbe", probe, *sorted(generated)], env=verilator_env())
                log = run([obj / "VReleaseProbe"])
                assert f"STAGED {case.name} release PASS" in log, log
                release_status = "simulated"
        status += f", release {release_status}"
    print("PASS", case.name, backend, status, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--emit", type=Path, help="write projects and cases.tsv to a new directory")
    parser.add_argument("--run", type=Path, default=ROOT, help="repository containing build/")
    parser.add_argument("--backend", choices=("sim", "rtl", "circt", "all"))
    parser.add_argument("--case", action="append", help="run only these cases (may repeat)")
    args = parser.parse_args()
    if args.emit:
        args.emit.mkdir()
        write_cases(args.emit)
        return
    backends = ["sim", "rtl"] + (["circt"] if CIRCT else [])
    if args.backend and args.backend != "all":
        backends = [args.backend]
    quick = LITE and args.backend is None and not args.case
    with tempfile.TemporaryDirectory(prefix="vul-staged-") as tmp:
        root = Path(tmp)
        cases = write_cases(root)
        for name in args.case or cases:
            if name not in cases:
                parser.error("unknown case " + name)
            for backend in backends:
                if quick and name == "direct" and backend != "sim":
                    continue  # regression/tools/lite.py runs both RTL drivers separately.
                tool = args.run.resolve() / "build" / ("vulsimgen" if backend == "sim" else "vulrtlgen")
                check(root / name, root / "out", tool, backend, cases[name], quick)


if __name__ == "__main__":
    main()
