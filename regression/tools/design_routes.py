"""Check the same test harness through direct VULIR, server and offline builds."""
import argparse
from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
from contextlib import contextmanager
import hashlib
from itertools import zip_longest
import json
import os
from pathlib import Path
import re
import select
import shutil
import subprocess
import tempfile
import time

if __package__:
    from .cxx import compiler, compiler_env
else:
    from cxx import compiler, compiler_env

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "build"
PRODCON = "example/prodcon/Main.utb"
SIM_ONLY = "example/component_sim_only/Main.utb"
SMOKE = [PRODCON, "example/apiinline_proxy/Main.utb", "example/component_v1/typed_fifo/Main.utb"]
BACKENDS = ("sim", "rtl") if os.getenv("VUL_REGRESSION_CIRCT") == "0" else ("sim", "rtl", "circt")
LARGE = ("example/ooo_backend/test/MainWide.utb", "example/ooo_backend/test/MainNarrow.utb")


def select_cases(parser, requested, lite):
    discovered = {p.relative_to(ROOT).as_posix() for tree in ("example", "regression")
                  for p in (ROOT / tree).rglob("*.utb") if p.is_file()}
    cases = set(requested or (SMOKE if lite else discovered))
    if not cases or cases - discovered:
        parser.error(f"missing .utb cases: {sorted(cases - discovered)}")
    return cases


def run_variants(case, worker, *args):
    # Keep the original package in addition to the all-backend single-file binding.
    result = worker(case, *args, False)
    if case == SIM_ONLY:
        result["simulation_package"] = worker(case, *args, True)
    return result


def run_cases(cases, jobs, worker, *args):
    # Start the large builds early, but admit only one at a time. Each worker
    # owns a project through all its variants and sequential backend checks.
    large = [case for case in LARGE if case in cases]
    other = sorted(cases.difference(LARGE), reverse=True)
    pending = {}
    with ThreadPoolExecutor(jobs) as pool:
        while large or other or pending:
            if large and not any(case in LARGE for case in pending.values()):
                case = large.pop(0)
                pending[pool.submit(run_variants, case, worker, *args)] = case
            while other and len(pending) < jobs:
                case = other.pop()
                pending[pool.submit(run_variants, case, worker, *args)] = case
            done, _ = wait(pending, return_when=FIRST_COMPLETED)
            for task in done:
                yield pending.pop(task), task.result()


def environment(cwd):
    return compiler_env(HOME=str(cwd), TMPDIR=str(cwd / "tmp"),
                        MAKEFLAGS="-j1 OPT_FAST=-O0 OPT_SLOW=-O0 OPT_GLOBAL=-O0", VULCOMP_DRIVER_MODE="build")


def invoke(cwd, *args, data=None):
    result = subprocess.run(args, cwd=cwd, input=data, env=environment(cwd), capture_output=True, text=True)
    if result.returncode:
        tail = (result.stdout + result.stderr)[-3000:]
        raise RuntimeError(f"{' '.join(map(str, args))} exited {result.returncode}\n{tail}")
    return result.stdout


def artifacts(output, backend, *, cross_input=False):
    required = (["main.cpp", "sim/top.impl.hpp", "VulTestMain.hpp"] if backend == "sim"
                else ["sim/top.sv", "VulTestMain.cpp"])
    for name in ["run.sh", *required]:
        if not (output / name).is_file() or not (output / name).stat().st_size:
            raise ValueError(f"missing or empty {name}")
    if not os.access(output / "run.sh", os.X_OK):
        raise ValueError("run.sh is not executable")
    result = {}
    for file in output.rglob("*"):
        if file.is_file():
            # Replay replaces source locations with logical names in debug metadata.
            data = file.read_bytes()
            if file.suffix == ".dbgmap":
                data = re.sub(rb"^(\d+) .+? (\d+ \d+)$", rb"\1 SOURCE \2", data, flags=re.M)
                if cross_input:
                    data = data.split(b"\n", 1)[0]
            elif file.suffix == ".signals":
                data = re.sub(rb'"[^"]+"(?= \d+ \d+)', b'"SOURCE"', data)
                if cross_input:
                    # Missing source spans can turn "pipeline" into "source"
                    # or "source" into "use". Keep signal names and RTL lines.
                    data = re.sub(rb"^(\S+ \d+) (source|use|pipeline)\b.*$", rb"\1", data, flags=re.M)
            elif file.suffix == ".dbg":
                # The snapshot materializes the identical delay model in a new directory.
                data = re.sub(rb"^pipeline delay_model=.+(/config/pipeline-delays\.json )",
                              rb"pipeline delay_model=\1", data, flags=re.M)
            result[file.relative_to(output).as_posix()] = (os.access(file, os.X_OK), hashlib.sha256(data).hexdigest())
    return result


def check_match(actual, expected):
    changed = sorted(k for k in actual.keys() | expected.keys() if actual.get(k) != expected.get(k))
    if changed:
        raise ValueError(f"{len(changed)} files differ from reference: {changed[:10]}")


def prepare(live, case, sim_only):
    (live / "tmp").mkdir()
    project = Path(*Path(case).parts[:2])
    sources = live / "src"
    shutil.copytree(ROOT / project, sources / project)
    if project == Path("regression/priority_dispatch"):
        shutil.copytree(ROOT / "example/priority_dispatch", sources / "example/priority_dispatch")
    bindings = {}
    if case == SIM_ONLY and not sim_only:
        module = live / "SimCounter.vul"
        shutil.copy(ROOT / "example/component_v1/SimCounter.vul", module)
        bindings["components"] = [str(module)]
    elif project.name.startswith("component_"):
        library = live / "library"
        shutil.copytree(ROOT / "example-component", library)
        bindings["libraries"] = [str(library)]
    return sources, bindings


def convert(live, case, path):
    main = live / "src" / case
    invoke(live, BIN / "vulcpp2ir", "-m", main, "-o", path)
    doc = json.loads(path.read_text())["document"]
    if not doc["entry"]["top"] or not doc["entry"]["harness"]:
        raise ValueError("missing design entry")
    slots = [item["slot"] for item in doc["imports"] if item["kind"] == "asset"]
    assets = {}
    if slots:
        slot, = slots
        rom, = main.parent.glob("*.hex")
        assets[slot] = str(shutil.copy(rom, live))
    return assets


def exchange(live, requests):
    output = invoke(live, BIN / "vulserver", data="".join(json.dumps(req) + "\n" for req in requests))
    replies = [json.loads(line) for line in output.splitlines()]
    if len(replies) != len(requests):
        raise ValueError(f"expected {len(requests)} replies, received {output[-2000:]}")
    return replies


def server(live, load, source, backends, rejected):
    requests = [{"op": "load", **load}]
    # The successful simulation must use the same session after RTL errors.
    for backend in rejected:
        requests.append({"op": "rtlgen", "circt": backend == "circt",
                         "out": str(live / f"{source}-{backend}")})
    for backend in backends:
        dest = live / f"{source}-{backend}"
        requests.append({"op": "simgen" if backend == "sim" else "rtlgen", "out": str(dest)})
        if backend == "circt":
            requests[-1]["circt"] = True
        requests.append({"op": "export", "backend": backend, "out": str(dest) + "-snapshot"})
    replies = exchange(live, requests)
    check_reply(replies[0])
    return replies


def check_provider_failure(failed, message, out):
    expected = "E_PROVIDER: Component SimCounter has no RTL implementation at top::counter"
    if not failed or expected not in message or out.exists():
        raise ValueError(f"expected {expected} with no output, got {message[-1000:]}")


def check_reply(reply):
    if reply.get("ok") is not True:
        raise ValueError(f"server replied {reply}")


def recovery(live, ir, reference):
    install = live / "install"
    install.mkdir()
    executable = install / "vulserver"
    shutil.copy(BIN / "vulserver", executable)
    # Snapshot input validation rejects symlinked library trees.
    for name in ("vullib", "config"):
        shutil.copytree(BIN / name, install / name)
    bad = live / "broken.json"
    bad.write_text("{")
    original = ir.read_bytes()
    draft = json.loads(original)
    # Keep the JSON and project structure valid. Zh== has nonzero padding bits.
    i, j, body = next((i, j, decl["body"])
                      for i, unit in enumerate(draft["document"]["units"])
                      for j, decl in enumerate(unit["decls"])
                      if decl.get("body", {}).get("lang") == "vulcppb64")
    body["text"] = "Zh=="
    invalid = live / "invalid-code.json"
    encoded = json.dumps(draft).encode()
    invalid.write_bytes(encoded)
    diagnostic = f"IR_JSON at /document/units/{i}/decls/{j}/body/text"
    busy = live / "busy"
    busy.mkdir()
    (busy / "keep").write_text("original")
    for dest in (live / "invalid-out", busy):
        result = subprocess.run([BIN / "vulbuild", "--ir", invalid, "--backend", "sim", "-o", dest],
                                cwd=live, env=environment(live), capture_output=True, text=True)
        if result.returncode <= 0 or diagnostic not in result.stderr:
            raise ValueError(f"expected vulbuild to reject invalid code at {diagnostic}, got {result}")
    if (live / "invalid-out").exists():
        raise ValueError("vulbuild created output for invalid code")
    output = live / "retained"
    saved = live / "retained-snapshot"
    log = live / "recovery.log"
    with log.open("w") as errors, subprocess.Popen(
            [executable], cwd=live, env=environment(live), text=True,
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=errors) as process:
        def request(op, *, reject=False, **fields):
            print(json.dumps({"op": op, **fields}, default=str), file=process.stdin, flush=True)
            if not select.select([process.stdout], [], [], 30)[0]:
                raise TimeoutError(f"no reply to {op}")
            line = process.stdout.readline()
            if not line:
                raise RuntimeError(f"server closed during {op}: {log.read_text()[-1500:]}")
            reply = json.loads(line)
            if reject:
                if reply.get("ok") is not False or not reply.get("error"):
                    raise ValueError(f"expected {op} failure, got {reply}")
            else:
                check_reply(reply)
            return reply

        try:
            request("simgen", out=live / "before-load", reject=True)
            request("load", ir=ir)
            # Simulate relinking a running server only after load was acknowledged.
            # Linux now reports a deleted executable via /proc/self/exe.
            replacement = install / "replacement"
            replacement.write_text("relinked")
            replacement.replace(executable)
            request("unknown", out=live / "unknown", reject=True)
            request("load", ir=bad, reject=True)
            failure = request("load", ir=invalid, reject=True)
            if diagnostic not in failure["error"]:
                raise ValueError(f"expected {diagnostic}, got {failure}")
            request("simgen", out=busy, reject=True)
            request("simgen", out=output)
            snapshot(saved, "rtl", request("export", backend="rtl", out=saved))
            request("load", main=live / "hidden" / PRODCON)
            request("simgen", out=live / "reloaded")
            process.stdin.close()
            if process.wait(timeout=10) or process.stdout.read():
                raise RuntimeError(f"unexpected server shutdown: {log.read_text()[-1500:]}")
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
    if invalid.read_bytes() != encoded or ir.read_bytes() != original:
        raise ValueError("loading a draft changed the input file")
    check_match(artifacts(live / "reloaded", "sim", cross_input=True),
                artifacts(output, "sim", cross_input=True))
    if ((live / "before-load").exists() or (live / "unknown").exists() or
            list(busy.iterdir()) != [busy / "keep"] or (busy / "keep").read_text() != "original"):
        raise ValueError("failed request changed output")
    check_match(artifacts(output, "sim"), reference)


def snapshot(path, backend, reply):
    manifest = json.loads((path / "manifest.json").read_text())
    target = manifest["request"]["target"]
    expected = ("rtl", "circt") if backend == "circt" else (backend, "native")
    if (target["backend"], target["route"]) != expected or manifest["snapshotId"] != reply["snapshot"]:
        raise ValueError(f"unexpected snapshot target {target}")


def replay_command(out, backend):
    if backend != "sim":
        return [out / "run.sh"]
    extra = sorted((out / "components").rglob("*.cpp"))
    return [compiler(), "-std=c++20", "-O0", "-I.", "main.cpp", *extra, "-o", "Main"]


def compile_replay(out, backend):
    (out / "tmp").mkdir()
    invoke(out, *replay_command(out, backend))
    if backend == "sim":
        program = out / "Main"
    else:
        program, = (p for p in (out / "obj_dir").glob("V*") if p.is_file() and os.access(p, os.X_OK))
    if not os.access(program, os.X_OK):
        raise ValueError(f"missing executable {program}")
    return program


def simulate(program, out, report):
    # Direct execution separates the application's stdout from the build script
    # and lets subprocess.kill stop the simulation itself on timeout.
    try:
        process = subprocess.run([program], cwd=out, env=environment(out), stdin=subprocess.DEVNULL,
                                 capture_output=True, timeout=90)
    except subprocess.TimeoutExpired as error:
        tail = ((error.stdout or b"") + (error.stderr or b""))[-2000:]
        report.update(exit=None, timeout=True)
        raise RuntimeError(f"timeout after 90s\n{tail.decode(errors='replace')}") from error
    stdout = process.stdout.replace(os.fsencode(out), b"<out>")
    report.update(exit=process.returncode, sha256=hashlib.sha256(stdout).hexdigest(), bytes=len(stdout))
    if process.returncode:
        tail = (process.stdout + process.stderr)[-2500:].decode(errors="replace")
        raise RuntimeError(f"exit {process.returncode}\n{tail}")
    return stdout


def compare_stdout(actual, expected):
    if actual != expected:
        lines = zip_longest(expected.splitlines(keepends=True), actual.splitlines(keepends=True))
        for n, (left, right) in enumerate(lines, 1):
            if left != right:
                raise ValueError(f"stdout line {n}: expected {str(left)[:500]}, got {str(right)[:500]}")


def matrix(work, case, stages, runs, backends, rejected):
    @contextmanager
    def check(label):
        try:
            yield
            stages[label] = "PASS"
        except Exception as error:
            stages[label] = f"FAIL {error}"

    references = {}
    native = {}
    exports = {}
    with tempfile.TemporaryDirectory(dir=work) as folder:
        live = Path(folder)
        sources, bindings = prepare(live, case, bool(rejected))
        ir = live / "design.vulir.json"
        assets = None
        with check("vulcpp2ir"):
            assets = convert(live, case, ir)

        # No physical sources at their original paths during either IR import.
        sources.rename(live / "hidden")
        if assets is not None:
            options = ["--ir", ir]
            for key, flag in (("components", "-c"), ("libraries", "-C")):
                for component in bindings.get(key, []):
                    options.extend([flag, component])
            for slot, path in assets.items():
                options.extend(["--asset", f"{slot}={path}"])
            for backend in rejected:
                out = live / f"direct-{backend}"
                with check(f"direct.reject.{backend}"):
                    result = subprocess.run([BIN / "vulbuild", *options, "--backend", backend, "-o", out],
                                            cwd=live, env=environment(live), capture_output=True, text=True)
                    check_provider_failure(result.returncode > 0, result.stderr, out)
            for backend in backends:
                out = live / f"direct-{backend}"
                with check(f"direct.{backend}"):
                    invoke(live, BIN / "vulbuild", *options, "--backend", backend, "-o", out)
                    references[backend] = artifacts(out, backend)
            if case == PRODCON and "sim" in references:
                with check("recovery"):
                    recovery(live, ir, references["sim"])

        for source in ("vulcpp", "ir"):
            if source == "vulcpp":
                (live / "hidden").rename(sources)
                load = {"main": str(sources / case)}
            else:
                sources.rename(live / "hidden")
                if assets is None:
                    continue
                load = {"ir": str(ir), "assets": assets}
            replies = None
            with check(f"{source}.load"):
                replies = server(live, {**load, **bindings}, source, backends, rejected)
            if replies is None:
                continue
            for backend in rejected:
                with check(f"{source}.reject.{backend}"):
                    reply = replies.pop(1)
                    check_provider_failure(reply.get("ok") is False, reply.get("error", ""),
                                           live / f"{source}-{backend}")
            for idx, backend in enumerate(backends):
                dest = live / f"{source}-{backend}"
                with check(f"{source}.generate.{backend}"):
                    check_reply(replies[1 + 2 * idx])
                    result = artifacts(dest, backend)
                    if source == "vulcpp":
                        native[backend] = result
                        if backend in references:
                            # The exchange document omits Environment.sources.
                            check_match(artifacts(dest, backend, cross_input=True),
                                        artifacts(live / f"direct-{backend}", backend, cross_input=True))
                    elif backend in references:
                        check_match(result, references[backend])
                with check(f"{source}.export.{backend}"):
                    check_reply(replies[2 + 2 * idx])
                    path = live / f"{source}-{backend}-snapshot"
                    snapshot(path, backend, replies[2 + 2 * idx])
                    exports[source, backend] = path.rename(work / path.name)

    # Both servers have exited and the entire producer tree has been removed.
    expected_stdout = None
    for (source, backend), path in exports.items():
        cwd = work / f"offline-{source}-{backend}"
        (cwd / "tmp").mkdir(parents=True)
        out = cwd / "out"
        with check(f"{source}.replay.{backend}"):
            invoke(cwd, BIN / "vulbuild", "--snapshot", path, "-o", out)
            result = artifacts(out, backend)
            expected = native if source == "vulcpp" else references
            if backend in expected:
                check_match(result, expected[backend])
        if source == "ir" and f"compile.{backend}" in stages and out.is_dir():
            program = None
            with check(f"compile.{backend}"):
                program = compile_replay(out, backend)
            if program and f"run.{backend}" in stages:
                with check(f"run.{backend}"):
                    runs[backend] = {}
                    stdout = simulate(program, out, runs[backend])
                    if case == PRODCON:
                        compare_stdout(stdout, "".join(f"{2*i}: Output: {i*(i-1)}\n" for i in range(10)).encode())
                    if expected_stdout is None:
                        expected_stdout = stdout
                    else:
                        compare_stdout(stdout, expected_stdout)


def run_design(case, compile_all, run_all, sim_only=False):
    backends = ("sim",) if sim_only else BACKENDS
    rejected = BACKENDS[1:] if sim_only else ()
    stages = {"vulcpp2ir": "BLOCKED"}
    if case == PRODCON:
        stages["recovery"] = "BLOCKED"
    stages.update({f"direct.{b}": "BLOCKED" for b in backends})
    stages.update({f"{src}.reject.{b}": "BLOCKED" for src in ("direct", "vulcpp", "ir") for b in rejected})
    for source in ("vulcpp", "ir"):
        stages[f"{source}.load"] = "BLOCKED"
        stages.update({f"{source}.{op}.{b}": "BLOCKED"
                       for op in ("generate", "export", "replay") for b in backends})
    if compile_all or run_all or case == PRODCON:
        stages.update({f"compile.{b}": "BLOCKED" for b in backends})
    if run_all or case == PRODCON:
        stages.update({f"run.{b}": "BLOCKED" for b in backends})
    runs = {}
    start = time.monotonic()
    try:
        with tempfile.TemporaryDirectory(prefix="vul-routes-") as folder:
            matrix(Path(folder), case, stages, runs, backends, rejected)
    except Exception as error:
        stages["setup"] = f"FAIL {error}"
    status = "PASS" if all(v == "PASS" for v in stages.values()) else "FAIL"
    return {"status": status, "seconds": round(time.monotonic() - start, 2), "stages": stages, "runs": runs}


def main(lite=False):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jobs", type=int, default=os.getenv("VUL_REGRESSION_JOBS", "4"))
    parser.add_argument("--compile", action="store_true", help="compile each replayed IR backend once")
    parser.add_argument("--run", action="store_true", help="also run each executable and compare stdout")
    parser.add_argument("--case", action="append", help="repository-relative .utb path (repeatable)")
    parser.add_argument("--report", type=Path, help="write the per-case results as JSON")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    cases = select_cases(parser, args.case, lite)
    results = {}
    start = time.monotonic()
    for case, result in run_cases(cases, args.jobs, run_design, args.compile, args.run):
        if "simulation_package" in result and result["simulation_package"]["status"] != "PASS":
            result["status"] = "FAIL"
        results[case] = result
        print(json.dumps({"case": case, **result}, ensure_ascii=False), flush=True)
    print(f"BuildSnapshot matrix {time.monotonic() - start:.2f}s", flush=True)
    if "circt" not in BACKENDS:
        print("BuildSnapshot circt SKIP (VUL_REGRESSION_CIRCT=0)", flush=True)
    failures = sorted(case for case, row in results.items() if row["status"] != "PASS")
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(results, sort_keys=True, indent=2, ensure_ascii=False) + "\n")
    print(f"{len(cases) - len(failures)}/{len(cases)} PASS, {len(failures)} FAIL")
    for case in failures:
        print(f"FAIL {case}")
    return int(bool(failures))


if __name__ == "__main__":
    raise SystemExit(main())
