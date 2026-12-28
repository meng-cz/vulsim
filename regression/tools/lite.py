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

from parallel import dispatch, job_limit

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build"
FULL = os.getenv("VUL_REGRESSION_LEVEL") == "full"
LEVEL = "full" if FULL else "lite"
LOGS = BUILD / "regression" / LEVEL
CXX = shlex.split(os.environ.get("CXX", "c++"))


def run(args, log, cwd=ROOT, env=None):
    print("$", shlex.join(map(str, args)), file=log, flush=True)
    subprocess.run(args, cwd=cwd, env=env, check=True, stdout=log, stderr=subprocess.STDOUT)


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
    run([*CXX, "-std=c++20", "-fsyntax-only", "-Iobj_dir", "-I", include,
         "-I", include / "vltstd", driver], log, out)


def check(source, backend, include, slots):
    name = source.name if not backend else f"{source.parent.name}-{backend}"
    path = (BUILD if FULL and backend else LOGS) / f"{name}.log"
    start = time.monotonic()
    with path.open("w") as log:
        try:
            if not backend:
                cmd = [sys.executable, source]
                if source.name == "generator_components_v1.py":
                    cmd.extend(["--report", BUILD / f"components-{LEVEL}.json"])
                run(cmd, log, env=dict(os.environ, VUL_REGRESSION_JOBS=str(slots)))
            else:
                out = BUILD / name
                generator = BUILD / ("vulsimgen" if backend == "sim" else "vulrtlgen")
                flags = ["--circt"] if backend == "circt" else []
                run([generator, *flags, "-m", source, "-f", "-o", out], log)
                if FULL or source.parent.name in ("asyncqueue", "cdc", "clock_schedule", "smoke",
                                                    "pipeline_bubbles", "pipeline_callbacks",
                                                    "pipeline_decomp", "staged_pipeline"):
                    run([out / "run.sh"], log)
                elif backend == "sim":
                    # The reference checks are cheap. Avoid optimizing their C++.
                    run([*CXX, "-std=c++20", "-O0", "main.cpp", "-I.", "-o", "Main"], log, out)
                    run([out / "Main"], log, out)
                else:
                    check_rtl(out, include, log)
        except (OSError, ValueError, subprocess.CalledProcessError) as exc:
            print(exc, file=log)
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


def run_suite(sources, jobs):
    start = time.monotonic()
    backends = ["sim", "rtl"]
    if os.environ.get("VUL_REGRESSION_CIRCT") != "0":
        backends.append("circt")
    include = Path(subprocess.check_output(["verilator", "--getenv", "VERILATOR_ROOT"],
                                           text=True).strip()) / "include"
    # These short simulations spend most of their time compiling Verilator's
    # runtime and model. Each ordinary task already occupies one slot.
    if not FULL:
        os.environ.setdefault("MAKEFLAGS", "OPT_FAST=-O0 OPT_GLOBAL=-O0")
    os.environ["MAKEFLAGS"] = (os.environ.get("MAKEFLAGS", "") + " -j1").strip()
    os.environ["CMAKE_BUILD_PARALLEL_LEVEL"] = "1"
    LOGS.mkdir(parents=True, exist_ok=True)
    tasks = []
    for source in sources:
        for backend in ([""] if source.suffix == ".py" else backends):
            tasks.append((source, backend))
    # Start the large designs and the longer standalone tests first.
    first = {"array", "dma2", "smoke", "pipeline_bubbles", "pipeline_callbacks", "pipeline_decomp",
             "generator_staged_pipeline.py", "generator_pipeline_rtl_fixes.py", "generator_pipeline_debug.py",
             "generator_asyncqueue.py", "generator_components.py", "design_routes.py",
             "generator_pipeline.py", "generator_pipeline_decomp.py", "generator_schedulers.py", "vulcpp2ir.py",
             "generator_pipeline_instances.py", "generator_query_api.py",
             "generator_components_v1.py", "generator_array_instances.py", "generator_declaration_api.py"}
    tasks.sort(key=lambda t: t[1] == "sim" or
               (t[0].parent.name if t[1] else t[0].name) not in first)
    print(f"[{LEVEL}] {len(tasks)} jobs, parallelism {jobs}, logs in {LOGS}", flush=True)
    failures = []
    failed_sources = set()
    with ThreadPoolExecutor(jobs) as pool:
        # Leave room for other tests while preserving two-way cache and
        # matrix checks whenever the overall budget allows them.
        widths = {"generator_components_v1.py": min(jobs, max(2, (jobs + 1) // 2)),
                  "design_routes.py": min(4, (jobs + 1) // 2) if FULL else 1,
                  "generator_pipeline_delays.py": min(2, jobs)}
        plan = []
        for src, backend in tasks:
            slots = widths.get(src.name, 1)
            plan.append((slots, (src, backend, include, slots)))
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
