#!/usr/bin/env python3
"""Cumulative component acceptance. Run from any directory, e.g. --case A42 --seed 37."""
import argparse
from concurrent.futures import ProcessPoolExecutor
import importlib
import json
import os
from pathlib import Path
import shutil
import sys
import subprocess
import tempfile
import time
import traceback

import generator_components as old
from tools.parallel import dispatch, job_limit

ROOT = old.ROOT
LITE = os.environ.get("VUL_REGRESSION_LEVEL") == "lite"
CIRCT = os.environ.get("VUL_REGRESSION_CIRCT", "1") != "0"
PHASES = ["P" + str(i) for i in range(7)]
CASES = {("B" if not phase else "A") + str(phase) + str(i): phase
         for phase, n in enumerate((4, 5, 6, 6, 5, 6, 5)) for i in range(1, n+1)}


class Context:
    def __init__(self, tmp, seed, case, jobs):
        self.jobs = jobs
        self.root, self.tmp, self.seed = ROOT, tmp, seed
        self.lite, self.circt = LITE, CIRCT
        self.backends = backends(case)
        self.commands = []
        self.metrics = {}

    def run(self, *cmd, cwd=None, error=None, env=None, timeout=360):
        invocation = dict(command=list(map(str, cmd)), cwd=str(cwd or ROOT),
                          expected=error or "exit 0")
        self.commands.append(invocation)
        start = time.monotonic()
        proc = subprocess.run(invocation["command"], cwd=cwd or ROOT, text=True, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, timeout=timeout, env=env)
        invocation.update(exit_code=proc.returncode, seconds=round(time.monotonic()-start, 5),
                          log=proc.stdout[-4096:].replace(str(self.tmp), "<tmp>"))
        if error is None:
            assert proc.returncode == 0, proc.stdout[-4096:]
        else:
            assert proc.returncode != 0 and error in proc.stdout, proc.stdout[-4096:]
        return proc.stdout


def B01(ctx):
    archive = ctx.tmp / "relay.vulcomp"
    old.package_zip(archive, old.RELAY)
    for i, args in enumerate([("-c", old.RELAY), ("-C", old.LIBRARY), ("-c", archive)]):
        out = ctx.tmp / str(i)
        ctx.run("build/vulsimgen", "-m", old.RELAY_MAIN, "-o", out, *args)
        assert (out / "build.sh").read_text().count("relay_math.cpp") == 1
        assert old.EXPECTED_RELAY in ctx.run("bash", out / "run.sh")


def B02(ctx):
    old.test_variants(ctx.tmp)
    top = (ctx.tmp / "variant-rtl/sim/top.sv").read_text()
    for i in range(3):
        assert f".STEP({i})" in top and f".DELTA({2*i})" in top


def B03(ctx):
    if ctx.lite:
        # generator_components.py already runs the full CDC suite in lite.
        out = ctx.tmp / "async"
        ctx.run("build/vulsimgen", "-m", old.ROOT / "example/component_async/Main.utb",
                "-C", old.LIBRARY, "-o", out)
        assert "component CDC passed" in ctx.run("bash", out / "run.sh")
    else:
        old.test_async_ports(ctx.tmp)
    out = ctx.tmp / "counter"
    ctx.run("build/vulsimgen", "-m", old.SIM_MAIN, "-C", old.LIBRARY, "-o", out)
    assert "component count: 9" in ctx.run("bash", out / "run.sh")
    ctx.run("build/vulrtlgen", "-m", old.SIM_MAIN, "-C", old.LIBRARY, "-o", out,
            error="Component SimCounter has no RTL implementation at top::counter")


def B04(ctx):
    old.test_variant_rejections(ctx.tmp)
    library = ctx.tmp / "lib"
    shutil.copytree(old.RELAY, library / "second")
    shutil.copytree(old.COUNTER, library / "unused")
    (library / "unused/interface.vul").unlink()
    out = ctx.tmp / "sim"
    log = ctx.run("build/vulsimgen", "-m", old.RELAY_MAIN, "-C", old.LIBRARY, "-C", library, "-o", out)
    assert "OffsetRelay" in log and str(library / "second") in log
    assert not (out / "components/StepCounter").exists()
    shutil.copytree(old.RELAY, library / "other")
    ctx.run("build/vulsimgen", "-m", old.RELAY_MAIN, "-C", library, "-o", out, error="Duplicate")
    archive = ctx.tmp / "bad.vulcomp"
    old.package_zip(archive, old.RELAY, ("../escape", ""))
    ctx.run("build/vulsimgen", "-m", old.RELAY_MAIN, "-c", archive, "-o", out, error="Invalid component path")


def benchmark(ctx):
    # Three child instances, 2M active edges. Keep I/O out of the measured loop.
    work = ctx.tmp / "bench"
    shutil.copytree(old.COUNTER_MAIN.parent, work)
    main = work / "Main.utb"
    main.write_text(main.read_text().replace("i < 3", "i < 2000000").replace(
        'printf(', 'if (c == 7999996) printf('))
    out = ctx.tmp / "throughput"
    ctx.run("build/vulsimgen", "-m", main, "-C", old.LIBRARY, "-o", out)
    ctx.metrics.update(generate_seconds=ctx.commands[-1]["seconds"],
                       files=sum(f.is_file() for f in out.rglob("*")), instances=4,
                       counter_configurations=3, cycles=2000000)
    ctx.run("bash", out / "build.sh")
    ctx.metrics["compile_seconds"] = ctx.commands[-1]["seconds"]
    for _ in range(3):
        assert "step counters: 0 3999998 7999996" in ctx.run(out / "Main", cwd=out)
    ctx.metrics["cycles_per_second"] = int(2000000 / sorted(x["seconds"] for x in ctx.commands[-3:])[1])


def A61(ctx):
    from tools.component_author import check_author
    check_author(ctx)


def A62(ctx):
    from tools.component_bindings import check_bindings
    check_bindings(ctx)


def A63(ctx):
    from tools.component_dev import check_dev
    check_dev(ctx)


def A64(ctx):
    from tools.component_workflow import check_distribution
    check_distribution(ctx)


def A65(ctx):
    from tools.component_workflow import check_matrix
    check_matrix(ctx)


def load_cases():
    for module in ("integration", "generics", "providers", "cycles"):
        path = ROOT / "regression/tools" / f"component_{module}.py"
        if path.is_file():
            functions = vars(importlib.import_module("tools.component_" + module))
            globals().update({k: v for k, v in functions.items() if k in CASES})


def backends(name):
    """Target coverage, shared by --list, the runner and the JSON report."""
    if name in ("A21", "A25", "A55"):
        return ["frontend"]
    if LITE and name in ("A15", "A45"):
        return ["rtl"]
    if name in ("B01", "A14", "A34", "A35", "A64") or (
            LITE and name in ("A13", "A24", "A43", "A63", "A65")):
        return ["sim"]
    if name in ("A11", "A31", "A45", "A51", "A53", "B04", "A33", "A36", "A24", "A26", "A63") or (
            LITE and name in ("B02", "B03", "A22", "A23", "A32", "A41", "A52", "A54", "A56", "A61", "A62")):
        return ["sim", "rtl"]
    return ["sim", "rtl"] + (["circt"] if CIRCT else [])


def run_case(name, seed, revision, slots):
    load_cases()
    with tempfile.TemporaryDirectory(prefix=f"vul-{name}-") as temp:
        ctx = Context(Path(temp), seed, name, slots)
        row = dict(id=name, phase=PHASES[CASES[name]], revision=revision, seed=seed,
                   backends=ctx.backends, configuration="lite" if LITE else "full",
                   commands=ctx.commands, metrics=ctx.metrics,
                   expected="all assertions pass", status="BLOCKED", actual="not implemented")
        original_run = old.run
        old.run = ctx.run
        try:
            function = globals().get(name)
            missing = [tool for tool in ("verilator","circt-opt")
                       if ("rtl" if tool == "verilator" else "circt") in ctx.backends
                       and not shutil.which(tool)]
            if missing:
                row["actual"] = "missing " + ", ".join(missing)
            elif function:
                function(ctx)
                if name == "B02" and not ctx.lite:
                    benchmark(ctx)
                row.update(status="PASS", actual="all assertions passed")
        except (FileNotFoundError, subprocess.TimeoutExpired):
            row.update(actual=traceback.format_exc())
        except Exception:
            row.update(status="FAIL", actual=traceback.format_exc())
        finally:
            old.run = original_run
        print(name, row["status"], row["actual"] if row["status"] != "PASS" else "", flush=True)
        return row


def main():
    if not __debug__:
        sys.exit("Run acceptance tests with Python assertions enabled")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--phase", choices=PHASES, default="P6")
    parser.add_argument("--case", choices=list(CASES))
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--report", type=Path)
    parser.add_argument("--seed", type=int, default=37)
    parser.add_argument("--jobs", type=int, default=os.getenv("VUL_COMPONENT_JOBS"),
                        help="component jobs, capped by VUL_REGRESSION_JOBS (default 4)")
    args = parser.parse_args()
    limit = job_limit()
    args.jobs = min(limit, args.jobs) if args.jobs is not None else limit
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    load_cases()
    cases = [args.case] if args.case else [k for k,v in CASES.items() if v <= PHASES.index(args.phase)]
    if args.list:
        for name in cases:
            print(name, PHASES[CASES[name]], "implemented" if name in globals() else "pending", *backends(name))
        return 0
    revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    records = {}
    with ProcessPoolExecutor(max_workers=min(len(cases),args.jobs)) as pool:
        # Dispatch expensive elaborations early. Reports stay in stable ID order.
        heavy = ("A41", "A32", "A42", "A44", "A22", "A56", "A54", "A62")
        schedule = sorted(cases, key=lambda name: heavy.index(name) if name in heavy else len(heavy))
        plan = []
        for name in schedule:
            slots = min(2, args.jobs) if name in ("A35", "A65") else 1
            plan.append((slots, (name, args.seed, revision, slots)))
        for _, row in dispatch(pool, run_case, plan, args.jobs):
            records[row["id"]] = row
            if args.report:
                args.report.parent.mkdir(parents=True, exist_ok=True)
                args.report.write_text(json.dumps([records[k] for k in cases if k in records], indent=2) + "\n")
    return int(any(row["status"] not in ("PASS", "SKIP") for row in records.values()))


if __name__ == "__main__":
    raise SystemExit(main())
