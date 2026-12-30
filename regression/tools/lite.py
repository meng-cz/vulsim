"""Run independent generator checks in parallel, keeping one log per job."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import fcntl
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import time
import traceback

from cxx import compiler
from parallel import dispatch, job_limit
from pipeline_checks import check_pipeline, check_staged_pass

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build"
FULL = os.getenv("VUL_REGRESSION_LEVEL") == "full"
LEVEL = "full" if FULL else "lite"
LOGS = BUILD / "regression" / LEVEL
PIPELINE = ROOT / "regression/pipeline/Main.utb"
STAGED = ROOT / "regression/staged_pipeline/Main.utb"
FIXTURES = {ROOT / "regression/generator_pipeline.py": PIPELINE,
            ROOT / "regression/generator_staged_pipeline.py": STAGED}


def run(args, log, cwd=ROOT, env=None, capture=False):
    print("$", shlex.join(map(str, args)), file=log, flush=True)
    if capture:
        start = log.tell()
    subprocess.run(args, cwd=cwd, env=env, check=True, stdout=log, stderr=subprocess.STDOUT)
    if capture:
        log.seek(start)
        return log.read()


def check_rtl(out, include, log):
    # Elaborate the complete design, then type-check the actual driver against
    # the fresh Verilator API. Lint alone misses stale C++ port accesses.
    header = (out / "sim/top.sv").read_text()
    top = re.search(r"^module\s+(\w+)\s*\(", header, re.MULTILINE)
    if not top:
        raise ValueError("Missing top module in sim/top.sv")
    sources = sorted(p.relative_to(out) for p in out.rglob("*.sv")
                     if p.relative_to(out).parts[0] not in ("obj_dir", "components"))
    components = ["-f", "components.f"] if (out / "components.f").exists() else []
    run(["verilator", "--cc", "--top-module", top[1], *components, *sources], log, out)
    driver, = out.glob("*.cpp")
    run([compiler(), "-std=c++20", "-fsyntax-only", "-Iobj_dir", "-I", include,
         "-I", include / "vltstd", driver], log, out)


def check(source, backend, include, slots, scheduled):
    name = source.name if not backend else f"{source.parent.name}-{backend}"
    path = (BUILD if FULL and backend else LOGS) / f"{name}.log"
    start = time.monotonic()
    with path.open("w+", errors="replace") as log:
        try:
            if not backend:
                cmd = [sys.executable, source]
                if source.name == "generator_components_v1.py":
                    cmd.extend(["--report", BUILD / f"components-{LEVEL}.json"])
                env = dict(os.environ, VUL_REGRESSION_JOBS=str(slots), VUL_REGRESSION_LEVEL=LEVEL)
                if scheduled:
                    env.update(VUL_SCHEDULED_BACKENDS=scheduled, VUL_SCHEDULED_PARENT=str(os.getpid()))
                run(cmd, log, env=env)
            else:
                out = BUILD / name
                generator = BUILD / ("vulsimgen" if backend == "sim" else "vulrtlgen")
                flags = ["--circt"] if backend == "circt" else []
                fixture = source.resolve()
                pipeline = FULL and fixture == PIPELINE
                staged = backend != "sim" and fixture == STAGED
                generation_log = run([generator, *flags, "-m", source, "-f", "-o", out],
                                     log, capture=pipeline)
                if FULL or source.parent.name in ("asyncqueue", "cdc", "clock_schedule", "smoke",
                                                    "pipeline_bubbles", "pipeline_callbacks",
                                                    "pipeline_decomp", "staged_pipeline"):
                    run_log = run([out / "run.sh"], log, capture=pipeline or staged)
                    if pipeline:
                        check_pipeline(out, backend, 3, generation_log, run_log)
                    elif staged:
                        check_staged_pass("direct", run_log)
                elif backend == "sim":
                    # The reference checks are cheap. Avoid optimizing their C++.
                    run([compiler(), "-std=c++20", "-O0", "main.cpp", "-I.", "-o", "Main"], log, out)
                    run([out / "Main"], log, out)
                else:
                    check_rtl(out, include, log)
        except (AssertionError, OSError, ValueError, subprocess.CalledProcessError):
            traceback.print_exc(file=log)
            return False, path, time.monotonic() - start
    return True, path, time.monotonic() - start


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", action="store_true", help="configure and build before testing")
    parser.add_argument("sources", nargs="+", type=Path)
    args = parser.parse_args()
    jobs = job_limit()
    BUILD.mkdir(exist_ok=True)
    with (BUILD / ".regression.lock").open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            sys.exit("Another regression is already running in this checkout")
        if args.build:
            build = ["cmake", "--build", "build", "--parallel", str(jobs)]
            if subprocess.call(["cmake", "-S", ".", "-B", "build"], cwd=ROOT) or subprocess.call(build, cwd=ROOT):
                return 1
        return run_suite(args.sources, jobs)


def task_plan(tasks, jobs, include):
    # Only hand off checks to the exact fixture and backends in this plan.
    owners = {fixture: [] for fixture in FIXTURES.values()}
    for source, backend in tasks:
        if backend:
            fixture = source.resolve()
            if fixture in owners:
                owners[fixture].append(backend)
    # Leave room for both long-running suites from the start when J > 1.
    half = (jobs + 1) // 2
    # Most of lite Static runs serially after its short matrix.
    static = min(4, half) if FULL else (1 if jobs <= 4 else 2)
    widths = {"vulir_static.py": static,
              "generator_staged_pipeline.py": min(2, max(1, jobs - static)),
              "generator_components_v1.py": min(jobs, max(2, half)),
              "design_routes.py": min(4, half) if FULL else 1,
              "generator_pipeline_delays.py": min(2, jobs)}
    # Start the large designs and the longer standalone tests first.
    first = {"array", "dma2", "smoke", "pipeline_bubbles", "pipeline_callbacks", "pipeline_decomp",
             "generator_pipeline_rtl_fixes.py", "generator_pipeline_debug.py",
             "generator_asyncqueue.py", "generator_components.py", "design_routes.py",
             "generator_pipeline.py", "generator_pipeline_decomp.py", "generator_schedulers.py", "vulcpp2ir.py",
             "generator_pipeline_instances.py", "generator_query_api.py", "vulir.py", "vulir_replay.py",
             "generator_components_v1.py", "generator_array_instances.py", "generator_declaration_api.py"}

    def priority(task):
        src, backend = task
        if src.name == "vulir_static.py":
            return 0
        if src.name == "generator_staged_pipeline.py":
            return 1
        return 2 if backend != "sim" and (src.parent.name if backend else src.name) in first else 3

    for src, backend in sorted(tasks, key=priority):
        slots = widths.get(src.name, 1)
        fixture = FIXTURES.get(src.resolve()) if not backend else None
        scheduled = ",".join(owners[fixture]) if fixture else ""
        yield slots, (src, backend, include, slots, scheduled)


def run_suite(sources, jobs):
    start = time.monotonic()
    backends = ["sim", "rtl"]
    if os.environ.get("VUL_REGRESSION_CIRCT") != "0":
        backends.append("circt")
    os.environ.pop("VUL_SCHEDULED_BACKENDS", None)
    os.environ.pop("VUL_SCHEDULED_PARENT", None)
    include = Path(subprocess.check_output(["verilator", "--getenv", "VERILATOR_ROOT"],
                                           text=True).strip()) / "include"
    # These short simulations spend most of their time compiling Verilator's
    # runtime and model. Each ordinary task already occupies one slot.
    if not FULL:
        os.environ.setdefault("MAKEFLAGS", "OPT_FAST=-O0 OPT_GLOBAL=-O0")
    os.environ["MAKEFLAGS"] = (os.environ.get("MAKEFLAGS", "") + " -j1").strip()
    os.environ["CMAKE_BUILD_PARALLEL_LEVEL"] = "1"
    LOGS.mkdir(parents=True, exist_ok=True)
    tasks = [(source, backend) for source in sources
             for backend in ([""] if source.suffix == ".py" else backends)]
    print(f"[{LEVEL}] {len(tasks)} jobs, parallelism {jobs}, logs in {LOGS}", flush=True)
    failures = []
    failed_sources = set()
    with ThreadPoolExecutor(jobs) as pool:
        plan = task_plan(tasks, jobs, include)
        for (src, *_), (ok, path, elapsed) in dispatch(pool, check, plan, jobs):
            print(f"[{'PASS' if ok else 'FAIL'}] {path.stem} ({elapsed:.1f}s)", flush=True)
            if not ok:
                failed_sources.add(src)
                failures.append(path)
                print("\n".join(path.read_text(errors="replace").splitlines()[-20:]), file=sys.stderr)
    print(f"[{LEVEL}] {len(tasks) - len(failures)} passed, {len(failures)} failed "
          f"in {time.monotonic() - start:.1f}s")
    if FULL:
        print(f"[regression] Results: {len(sources)-len(failed_sources)} passed, "
              f"{len(failed_sources)} failed (full)")
    for path in failures:
        print(f"  {path}")
    return int(bool(failures))


if __name__ == "__main__":
    raise SystemExit(main())
