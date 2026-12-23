"""Run independent generator checks in parallel, keeping one log per job."""
from concurrent.futures import ThreadPoolExecutor, as_completed
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build"
FULL = os.getenv("VUL_REGRESSION_LEVEL") == "full"
LEVEL = "full" if FULL else "lite"
LOGS = BUILD / "regression" / LEVEL
CXX = shlex.split(os.environ.get("CXX", "c++"))


def run(args, log, cwd=ROOT):
    print("$", shlex.join(map(str, args)), file=log, flush=True)
    subprocess.run(args, cwd=cwd, check=True, stdout=log, stderr=subprocess.STDOUT)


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


def check(source, backend, include):
    name = source.name if not backend else f"{source.parent.name}-{backend}"
    path = (BUILD if FULL and backend else LOGS) / f"{name}.log"
    start = time.monotonic()
    with path.open("w") as log:
        try:
            if not backend:
                cmd = [sys.executable, source]
                if source.name == "generator_components_v1.py":
                    cmd.extend(["--report", BUILD / f"components-{LEVEL}.json"])
                run(cmd, log)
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
    start = time.monotonic()
    limit = os.environ.get("VUL_REGRESSION_JOBS", str(min(12, os.cpu_count() or 1)))
    if not limit.isdecimal() or int(limit) < 1:
        sys.exit("VUL_REGRESSION_JOBS must be a positive integer")
    jobs = int(limit)
    backends = ["sim", "rtl"]
    if os.environ.get("VUL_REGRESSION_CIRCT") != "0":
        backends.append("circt")
    include = Path(subprocess.check_output(["verilator", "--getenv", "VERILATOR_ROOT"],
                                           text=True).strip()) / "include"
    # These short simulations spend most of their time compiling Verilator's
    # runtime and model. Keep user-supplied make flags and full builds intact.
    if not FULL:
        os.environ.setdefault("MAKEFLAGS", "OPT_FAST=-O0 OPT_GLOBAL=-O0")
    LOGS.mkdir(parents=True, exist_ok=True)
    tasks = []
    for source in map(Path, sys.argv[1:]):
        for backend in ([""] if source.suffix == ".py" else backends):
            tasks.append((source, backend))
    # Start the large designs and the longer standalone tests first.
    first = {"array", "dma2", "smoke", "pipeline_bubbles", "pipeline_callbacks", "pipeline_decomp",
             "generator_staged_pipeline.py", "generator_pipeline_rtl_fixes.py", "generator_pipeline_debug.py",
             "generator_asyncqueue.py", "generator_components.py",
             "generator_pipeline.py", "generator_pipeline_decomp.py", "generator_schedulers.py",
             "generator_pipeline_instances.py", "generator_query_api.py",
             "generator_components_v1.py", "generator_array_instances.py", "generator_declaration_api.py"}
    tasks.sort(key=lambda t: t[1] == "sim" or
               (t[0].parent.name if t[1] else t[0].name) not in first)
    print(f"[{LEVEL}] {len(tasks)} jobs, parallelism {jobs}, logs in {LOGS}", flush=True)
    failures = []
    failed_sources = set()
    with ThreadPoolExecutor(jobs) as pool:
        pending = {pool.submit(check, src, backend, include): src for src, backend in tasks}
        for future in as_completed(pending):
            ok, path, elapsed = future.result()
            print(f"[{'PASS' if ok else 'FAIL'}] {path.stem} ({elapsed:.1f}s)", flush=True)
            if not ok:
                failed_sources.add(pending[future])
                failures.append(path)
                print("\n".join(path.read_text(errors="replace").splitlines()[-20:]), file=sys.stderr)
    print(f"[{LEVEL}] {len(tasks) - len(failures)} passed, {len(failures)} failed "
          f"in {time.monotonic() - start:.1f}s")
    if FULL:
        print(f"[regression] Results: {len(sys.argv)-1-len(failed_sources)} passed, "
              f"{len(failed_sources)} failed (full)")
    for path in failures:
        print(f"  {path}")
    return int(bool(failures))


if __name__ == "__main__":
    raise SystemExit(main())
