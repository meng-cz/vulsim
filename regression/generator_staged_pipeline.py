#!/usr/bin/env python3
"""Exercise STAGED_PIPELINE timing, callback order, visibility and diagnostics."""
import argparse
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from generator_trace import check_timeline
from tools.cxx import compiler, verilator_env
from tools.parallel import dispatch, job_limit
from tools.pipeline_checks import check_staged_pass, scheduled_backends

ROOT = Path(__file__).resolve().parents[1]
CASES = ROOT / "regression/staged_pipeline_cases"
LITE = os.getenv("VUL_REGRESSION_LEVEL") == "lite"
CIRCT = os.getenv("VUL_REGRESSION_CIRCT") != "0"
POSITIVE = {
    "direct": ROOT / "regression/staged_pipeline",
    "registered": ROOT / "example/staged_pipeline",
    **{main.parent.name: main.parent for main in sorted(CASES.glob("*/Main.utb"))},
}

# Reviewed shared parser/scheduler diagnostics only. The first case for each
# code is the fixed hardware representative. New cases (even for a known code)
# and backend-specific errors stay on every enabled backend.
SHARED_DIAGNOSTICS = {
    "E_SP_POS": ("late_state", "outside", "inside_tick", "before_first", "after_last", "inside_stage"),
    "E_SP_NAME": ("adjacent_clash", "duplicate", "shadow"),
    "E_SP_SCOPE": ("skip_ireg", "skip_stage", "early_oreg", "cross_state", "reset_item", "reset_call"),
    "E_SP_IN": ("in_as_resp", "write_input", "field_write", "bit_write", "mixed_args"),
    "E_SP_OUT": ("drive_ovalid", "read_output", "compound", "out_as_arg", "field_compound",
                 "chain", "drive_resp"),
    "E_SP_ESCAPE": ("alias", "address", "unknown_alias"),
    "E_SP_DEF": ("wrong_slot", "clobber_slot", "missing_leaf", "early_return", "flush_missing",
                 "failed_resp", "missing_oreg", "failed_after_write"),
    "E_SP_CONTROL": ("state_element", "wrong_control", "external_stage", "unknown_gate", "runtime_gate"),
    "E_SP_PORT": ("unbound_driver", "duplicate_port", "overlap_port", "cross_stage_port",
                  "lambda_double", "loop_port", "duplicate_state_write"),
    "E_SP_ENTRY": ("switch_entry", "unguarded_push", "shadowed_ready", "double_push", "ternary_push",
                   "disjunct_push", "many_pushers", "bypass_ireg", "consume_direct"),
    "E_SP_ORDER": ("immediate_push", "priority_inversion", "order", "cycle_overwrite", "unused_arg"),
    "E_SP_CYCLE": ("resp_cycle", "cycle", "cycle_brace", "stall_cycle", "kill_cycle", "arg_cycle"),
}


def lite_sim_only(cases):
    # If a representative disappears or changes code, retain the whole group.
    return {name for code, (representative, *others) in SHARED_DIAGNOSTICS.items()
            if cases.get(representative) == code for name in others if cases.get(name) == code}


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


def run(times, phase, command, error=None, cwd=ROOT, env=None):
    start = time.monotonic()
    result = subprocess.run(command, cwd=cwd, env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    times["diagnostics" if error else phase].append(time.monotonic() - start)
    if error:
        matched = (result.returncode > 0 and re.search(rf"\b{re.escape(error)}\b", result.stdout)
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


def incremental_sim_build():
    # Match the generated build.sh fallback. Only prebuild if run.sh can
    # reuse the result without compiling the model a second time.
    if os.getenv("VULSIM_REBUILD") == "1" or not shutil.which("flock") or not shutil.which("make"):
        return False
    version = subprocess.run(["make", "--version"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    return version.stdout.startswith(b"GNU Make ")


def simulate(out, backend, times):
    env = dict(os.environ, VUL_CXX=compiler())
    if backend == "sim":
        if not incremental_sim_build():
            return run(times, "compile+run", [out / "run.sh"], cwd=out, env=env)
        run(times, "compile", ["bash", out / "build.sh"], cwd=out, env=env)
        return run(times, "run", [out / "run.sh"], cwd=out, env=env)
    # Let run.sh choose the generated top and the default compiler options.
    run(times, "compile", [out / "run.sh"], cwd=out, env=dict(env, VULCOMP_DRIVER_MODE="build"))
    return run(times, "run", [out / "run.sh"], cwd=out, env=dict(env, VULCOMP_DRIVER_MODE="run"))


def check_release(case, work, generator, error, times):
    # A hardware caller can wait for the combinational ready signal. Only
    # TestMain would require the answer before its callbacks are evaluated.
    if case.name == "immediate_push":
        error = None
    out = work / "release"
    run(times, "generate", [*generator, "-t", case / "Top.vul", "--release", "-o", out, "-f"], error)
    if error:
        return error
    generated = sorted(p for p in out.rglob("*") if p.is_file())
    assert generated and all(p.suffix in (".sv", ".v") for p in generated), generated
    top = re.search(r"^module\s+(\w+)\s*\(", (out / "top.sv").read_text(), re.MULTILINE)
    assert top, "Missing release top module"
    run(times, "lint", ["verilator", "--lint-only", "--top-module", top[1], *generated], cwd=work)
    probe = case / "ReleaseProbe.sv"
    if not probe.is_file():
        return "generated"
    # Exercise the final release RTL independently of TestMain.
    obj = work / "probe"
    run(times, "compile", ["verilator", "--binary", "--timing", "-j", "1", "--Mdir", obj,
                           "--top-module", "ReleaseProbe", probe, *generated], cwd=work, env=verilator_env())
    log = run(times, "run", [obj / "VReleaseProbe"], cwd=work)
    return check_staged_pass(f"{case.name} release", log)


def check_case(case, build, backends, error, quick, delegated):
    times = defaultdict(list)
    # Keep only the current workers' artifacts. Repeated --case selections
    # also get separate directories, even when executing simultaneously.
    with tempfile.TemporaryDirectory(dir=case.parent, prefix=f"out-{case.name}-") as tmp:
        for backend in backends:
            work = Path(tmp) / backend
            work.mkdir()
            hardware = backend != "sim"
            generator = [build / ("vulrtlgen" if hardware else "vulsimgen")]
            if backend == "circt":
                generator.append("--circt")
            results = []
            if case.name == "direct" and hardware and backend in delegated:
                print(f"DELEGATED direct {backend} driver to staged_pipeline", flush=True)
            else:
                out = work / "driver"
                trace = direct_trace() if not hardware and case.name == "direct" else {}
                flags = ["--trace", ",".join(trace)] if trace else []
                run(times, "generate", [*generator, *flags, "-m", case / "Main.utb", "-o", out, "-f"], error)
                status = error or "generated"
                if not error and (not quick or not hardware or case.name in ("registered", "direct")):
                    status = check_staged_pass(case.name, simulate(out, backend, times))
                    if trace:
                        check_timeline(out / "trace.vcd", trace)
                results.append(status)
            if hardware and (not quick or case.name == "registered"):
                results.append("release " + check_release(case, work, generator, error, times))
            if results:
                print(f"PASS {case.name} {backend} {', '.join(results)}", flush=True)
    return times


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--emit", type=Path, help="write projects and cases.tsv to a new directory")
    parser.add_argument("--run", type=Path, help="repository containing build/")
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
    if not CIRCT and "circt" not in backends:
        print("CIRCT skipped (VUL_REGRESSION_CIRCT=0)")
    quick = LITE and args.backend is None and not args.case
    delegated = set() if args.backend or args.case or args.run else scheduled_backends()
    build = (args.run or ROOT).resolve() / "build"
    jobs = min(2, job_limit())
    os.environ["MAKEFLAGS"] = (os.getenv("MAKEFLAGS", "") + " -j1").strip()
    start = time.monotonic()
    with tempfile.TemporaryDirectory(prefix="vul-staged-") as tmp:
        root = Path(tmp)
        cases = write_cases(root)
        sim_only = lite_sim_only(cases) if quick else set()
        tasks = []
        for name in args.case or cases:
            if name not in cases:
                parser.error("unknown case " + name)
            selected = ["sim"] if name in sim_only else backends
            tasks.append((1, (root / name, build, selected, cases[name], quick, delegated)))
        totals = defaultdict(list)
        with ThreadPoolExecutor(jobs) as pool:
            for _, times in dispatch(pool, check_case, tasks, jobs):
                for phase, samples in times.items():
                    totals[phase].extend(samples)
    print(f"STAGED wall={time.monotonic() - start:.3f}s jobs={jobs} "
          "(summed command times, sim run includes incremental build check)")
    for phase in ("generate", "compile", "run", "diagnostics", "lint"):
        print(f"STAGED {phase} count={len(totals[phase])} time={sum(totals[phase]):.3f}s")
    if combined := totals["compile+run"]:
        print(f"STAGED compile+run count={len(combined)} time={sum(combined):.3f}s (non-incremental sim)")


if __name__ == "__main__":
    main()
