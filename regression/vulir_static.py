"""Compare direct generation with frontend-free VULIR-Static consumption."""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import traceback

from tools import design_routes as routes

sys.path.insert(0, str(Path(__file__).with_suffix("")))
import static_checks as checks
import units

ROOT, BIN = routes.ROOT, routes.BIN
ALL = ("sim", "rtl", "circt")
RUN = {routes.PRODCON, "example/array1d/Main.utb", "example/component_v1/typed_fifo/Main.utb",
       "example/component_variants/Main.utb", "example/cdc/Main.utb", "example/pipeline_requests/Main.utb"}
LONG_CASES = ("example/ooo_backend/test/MainWide.utb", "example/ooo_backend/test/MainNarrow.utb")


def produce(live, case, work, rows, original):
    sources, bindings = routes.prepare(live, case, original)
    draft = live / "design.json"
    assets = routes.convert(live, case, draft)
    package_args = units.arguments(units.prepare(live, case, original))
    shutil.rmtree(sources)
    args = ["--ir", draft]
    for file in bindings.get("components", []):
        args.extend(["-c", file])
    for library in bindings.get("libraries", []):
        args.extend(["-C", library])
    for slot, path in assets.items():
        args.extend(["--asset", f"{slot}={path}"])
    # The executable resolves config and vullib beside /proc/self/exe.
    tool, middle = live / "vulbuild", live / "vulir2static"
    for executable in (tool, middle):
        try:
            os.link(BIN / executable.name, executable)
        except OSError:
            shutil.copy(BIN / executable.name, executable)
    for tree in ("config", "vullib"):
        shutil.copytree(BIN / tree, live / tree)
    for route in routes.BACKENDS:
        row = rows[route]
        try:
            opts = [tool, *args, "--backend", route]
            standalone = [middle, *args, "--backend", route, *package_args]
            snapshot = work / route
            if original and route != "sim":
                for command in (opts, [*opts, "--emit-static"], standalone):
                    result = checks.start_tool(subprocess.run, [*command, "-o", snapshot], cwd=live,
                                               env=routes.environment(live), text=True, capture_output=True)
                    routes.check_provider_failure(result.returncode > 0, result.stderr, snapshot)
                row.update(status="N/A", reason="SimCounter is simulation-only (E_PROVIDER verified)")
                continue
            reference = live / route
            checks.start_tool(routes.invoke, live, *opts, "-o", reference)
            row["reference"] = checks.files(reference, route)
            published = live / ("published-" + route)
            checks.start_tool(routes.invoke, live, *opts, "--emit-static", "-o", published)
            row["publishedId"] = checks.manifest(published)["snapshotId"]
            stdout = checks.start_tool(routes.invoke, live, *standalone, "-o", snapshot)
            row["id"] = row["candidateId"] = checks.manifest(snapshot)["snapshotId"]
            doc = units.compare(snapshot, published, route, stdout)
            checks.check(case, doc, route)
        except Exception:
            row.update(status="FAIL", error=traceback.format_exc())


def matrix(case, run, lite, original=False):
    rows = {route: {"status": "PENDING" if route in routes.BACKENDS else "SKIP"} for route in ALL}
    try:
        with tempfile.TemporaryDirectory(prefix="vul-static-") as folder:
            work = Path(folder)
            with tempfile.TemporaryDirectory(dir=work) as live:
                produce(Path(live), case, work, rows, original)
            expected = None
            for route in routes.BACKENDS:
                row = rows[route]
                if row["status"] != "PENDING":
                    continue
                try:
                    snapshot = work / route
                    out = work / (route + "-out")
                    repeat = case == routes.PRODCON
                    if repeat:
                        cli = work / (route + "-cli")
                        checks.isolated(BIN / "vulbuild", work, "--static", snapshot, "-o", cli)
                        routes.check_match(checks.files(cli, route), row["reference"])
                        shutil.rmtree(cli)
                    output = checks.isolated(BIN / "vulstatic_consumer", work, snapshot, out, "--detach",
                                             *(["--repeat"] if repeat else []))
                    assert not snapshot.exists() and f"snapshot={row['id']}" in output
                    row["calls"] = output.splitlines()[0]
                    routes.check_match(checks.files(out, route), row["reference"])
                    if run or case in (RUN if not lite else {routes.PRODCON}):
                        program = routes.compile_replay(out, route)
                        row["run"] = {}
                        stdout = routes.simulate(program, out, row["run"])
                        if case == routes.PRODCON:
                            routes.compare_stdout(stdout, "".join(
                                f"{2*i}: Output: {i*(i-1)}\n" for i in range(10)).encode())
                        if expected is None:
                            expected = stdout
                        else:
                            routes.compare_stdout(stdout, expected)
                    row["status"] = "PASS"
                except Exception:
                    row.update(status="FAIL", error=traceback.format_exc())
    except Exception:
        for row in rows.values():
            if row["status"] == "PENDING":
                row.update(status="FAIL", error=traceback.format_exc())
    for row in rows.values():
        row.pop("reference", None)
    if case == routes.SIM_ONLY and not original:
        rows["simulation_package"] = matrix(case, run, lite, True)
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jobs", type=int, default=os.getenv("VUL_REGRESSION_JOBS", "4"))
    parser.add_argument("--case", action="append", help="relative .utb path, repeatable (matrix only)")
    parser.add_argument("--run", action="store_true", help="compile and execute every selected entry")
    parser.add_argument("--report", type=Path)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--matrix-only", action="store_true")
    group.add_argument("--checks-only", action="store_true")
    args = parser.parse_args()
    if args.jobs < 1 or args.checks_only and args.case:
        parser.error("expected positive --jobs and compatible case filters")
    lite = os.getenv("VUL_REGRESSION_LEVEL") == "lite"
    full = os.getenv("VUL_REGRESSION_LEVEL") == "full"
    found = {f.relative_to(ROOT).as_posix() for tree in ("example", "regression")
             for f in (ROOT / tree).rglob("*.utb") if f.is_file()}
    cases = set(args.case or (routes.SMOKE if lite else found))
    if not cases or cases - found:
        parser.error(f"missing .utb cases: {sorted(cases - found)}")
    result = {"matrix": {}, "checks": {}}
    failed = False
    if not args.checks_only:
        # Start the longest builds first so that smaller cases can fill the
        # remaining worker slots. Reports still use sorted project paths.
        queue = [case for case in LONG_CASES if case in cases] + sorted(cases.difference(LONG_CASES))
        with ThreadPoolExecutor(args.jobs) as pool:
            pending = {pool.submit(matrix, case, args.run or full, lite): case for case in queue}
            for task in as_completed(pending):
                case, rows = pending[task], task.result()
                result["matrix"][case] = rows
                print(json.dumps({"case": case, **rows}, ensure_ascii=False), flush=True)
        summary = {route: {status: sum(row[route]["status"] == status for row in result["matrix"].values())
                           for status in ("PASS", "FAIL", "N/A", "SKIP")} for route in ALL}
        result["summary"] = summary
        print(json.dumps(summary), flush=True)
        package = result["matrix"].get(routes.SIM_ONLY, {}).get("simulation_package", {})
        failed = any(row["FAIL"] for row in summary.values()) or any(
            row["status"] == "FAIL" for row in package.values())
    if not (args.matrix_only or args.case):
        import static_fixtures
        import driver_headers
        import negative
        import observations
        import publication
        for name, test in (("S01-S06,S09", static_fixtures.run), ("S05 driver headers", driver_headers.run),
                           ("S06-S07", negative.run), ("S08", observations.run),
                           ("A05 package units", units.run), ("A06 publication", publication.run)):
            try:
                with tempfile.TemporaryDirectory(prefix="vul-static-") as folder:
                    test(Path(folder), lite)
                result["checks"][name] = "PASS"
            except Exception:
                result["checks"][name] = "FAIL " + traceback.format_exc()
                failed = True
            print(name, result["checks"][name], flush=True)
        if full:
            name = "A01-A04 isolation"
            try:
                subprocess.run([sys.executable, "regression/vulir_static/isolation.py", "--jobs", str(args.jobs)],
                               cwd=ROOT, check=True)
                result["checks"][name] = "PASS"
            except Exception:
                result["checks"][name] = "FAIL " + traceback.format_exc()
                failed = True
            print(name, result["checks"][name], flush=True)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(result, sort_keys=True, indent=2, ensure_ascii=False) + "\n")
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
