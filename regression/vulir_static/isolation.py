"""DEV-016 A01–A05: physically separate VulCPP, Static capture and offline consumers."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack, contextmanager
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import tempfile
import time
import traceback

import profiles
import static_checks as checks
import units
from negative import contents
from tools import design_routes as routes
from tools.cxx import compiler

CASES = (routes.PRODCON, units.FIFO)


@contextmanager
def distribution(work, profile, jobs):
    """Keep the audit trail, retire the entire source and build before the next handoff."""
    folder = work / profile
    start = time.monotonic()
    try:
        program = profiles.build(folder, profile, jobs)
    finally:
        print(f"A01-A04 build {profile} {time.monotonic() - start:.2f}s jobs={jobs}", flush=True)
    build = folder / "build"
    for name in ("compile_commands.json", "targets.txt", "CMakeCache.txt"):
        shutil.copy(build / name, folder)
    yield program
    shutil.rmtree(folder / "vul")
    shutil.rmtree(build)
    assert not program.exists()


def export(live, frontend, case):
    live.mkdir()
    (live / "tmp").mkdir()
    source = live / "project"
    shutil.copytree(routes.ROOT / Path(case).parent, source)
    routes.invoke(live, frontend, "-m", source / "Main.utb", "-o", live / "draft.json")
    if case == units.FIFO:
        shutil.copytree(routes.ROOT / "example-component/FIFO", live / "library/FIFO")
        binding = units.export(live, "FIFO", "interface", "interface.vul", tool=frontend)
        binding.rename(live / "fifo.binding.json")
    shutil.rmtree(source)


def capture_environment(work, live):
    # A forbidden invocation must leave evidence even if the caller ignores failure.
    # Clang preprocessing and the SV checker remain available.
    traps = live / "bin"
    traps.mkdir()
    for name in ("vulcpp2ir", "vulsimgen", "vulrtlgen", "vulbuild", "vulserver", "predicate-expand",
                 "rtlzz", "circt-opt"):
        path = traps / name
        path.write_text('#!/bin/sh\necho "$0" >> "$FORBIDDEN_CALLS"\nexit 99\n')
        path.chmod(0o755)
    return {**routes.environment(live), "PATH": str(traps) + os.pathsep + os.environ["PATH"],
            "FORBIDDEN_CALLS": str(work / "forbidden.log")}


def capture_api(work, client, live, env, candidate):
    # Keep only the in-memory snapshot alive across removal of the Draft,
    # runtime and first on-disk copy. Synchronize with the client through stdin.
    source, saved = live / "api-input", work / "resaved"
    source.mkdir()
    shutil.copy(live / "draft.json", source)
    shutil.copytree(client.parent / "vul/vullib", source / "vullib")
    command = [client, source / "draft.json", source / "vullib", source / "first", saved]
    expected = checks.manifest(candidate)["snapshotId"]
    with subprocess.Popen(command, cwd=live, env=env, text=True, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE) as child:
        try:
            if not select.select([child.stdout], [], [], 90)[0]:
                raise TimeoutError("captureStatic client did not finish its first save")
            line = child.stdout.readline().strip()
            assert line == f"captured {expected}", line
            routes.check_match(contents(source / "first"), contents(candidate))
            shutil.rmtree(source)
            output, _ = child.communicate("\n", timeout=90)
            assert child.returncode == 0 and output.strip() == f"resaved {expected}", output
        finally:
            if child.poll() is None:
                child.kill()
    routes.check_match(contents(saved), contents(candidate))
    (work / "api.log").write_text(line + "\n" + output)
    print("A03 capture, query and detached resave PASS", expected, flush=True)


def capture(work, live, case, client):
    env = capture_environment(work, live)
    middle = client.parent / "vul/vulir2static"
    package = ["-C", live / "library"] if case == units.FIFO else []
    bindings = ["--unit-binding", live / "fifo.binding.json"] if package else []
    for route in routes.BACKENDS:
        folder = work / f"{live.name}-{route}"
        folder.mkdir()
        candidate, published = folder / "candidate", live / f"published-{route}"
        options = ["--ir", live / "draft.json", "--backend", route, *package]
        # The regular FULL host uses its own package reader. It never receives
        # a preconverted binding or any output of the isolated staticizer.
        routes.invoke(live, routes.BIN / "vulbuild", *options, "-o", folder / "ordinary")
        routes.invoke(live, routes.BIN / "vulbuild", *options, "--emit-static", "-o", published)
        command = [middle, *options, *bindings, "-o", candidate]
        result = subprocess.run(command, cwd=live, env=env, text=True, capture_output=True)
        (folder / "capture.log").write_text(result.stdout + result.stderr)
        if result.returncode:
            raise RuntimeError(f"{command} exited {result.returncode}: {result.stderr}")
        doc = units.compare(candidate, published, route, result.stdout)
        checks.check(case, doc, route)
        ids = {"candidate": doc["snapshotId"], "published": checks.manifest(published)["snapshotId"]}
        (folder / "ids.json").write_text(json.dumps(ids, indent=2) + "\n")
        if case == routes.PRODCON and route == "sim":
            capture_api(work, client, live, env, candidate)
        assert not (work / "forbidden.log").exists(), "forbidden staticizer subprocess"
        print("A01", folder.name, "Valid", ids, flush=True)


def simulate(folder, name, route):
    out = folder / name
    executable = routes.compile_replay(out, route)
    run = {}
    stdout = routes.simulate(executable, out, run)
    (folder / f"{name}.stdout").write_bytes(stdout)
    assert stdout, f"{name} produced no cycle events"
    return stdout, run


def capture_dynamic(work, live, frontend, client):
    folder = work / "GeneratedCounter-sim"
    folder.mkdir()
    env = capture_environment(work, live)
    middle = client.parent / "vul/vulir2static"
    _, _, stdout = units.capture_dynamic(live, frontend, middle, folder / "candidate", env)
    assert not (work / "forbidden.log").exists(), "forbidden staticizer subprocess"
    print("A05 GeneratedCounter, five requests from zero bindings", stdout.strip(), flush=True)


def consume_dynamic(work, client):
    folder = work / "GeneratedCounter-sim"
    candidate = folder / "candidate"
    expected = checks.manifest(candidate)["snapshotId"]
    result = checks.isolated(client, folder, candidate, folder / "offline")
    assert result.strip() == expected, result
    stdout, run = simulate(folder, "offline", "sim")
    assert b"GeneratedCounter PASS" in stdout.splitlines(), stdout[-500:]
    run.update(candidate=expected, requests=5, status="PASS")
    (folder / "run.json").write_text(json.dumps(run, indent=2) + "\n")
    print("A05 STATIC_SIM GeneratedCounter PASS", run, flush=True)


def consume(work, clients, case, route):
    folder = work / f"{Path(case).parent.name}-{route}"
    candidate = folder / "candidate"
    expected = checks.manifest(candidate)["snapshotId"]
    saved = folder / "reader-copy"
    result = checks.isolated(clients["READER"], folder, candidate, saved)
    assert result.split()[0] == expected, result
    routes.check_match(contents(saved), contents(candidate))

    selected, rejected = ("STATIC_SIM", "STATIC_RTL") if route == "sim" else ("STATIC_RTL", "STATIC_SIM")
    result = checks.isolated(clients[selected], folder, candidate, folder / "offline")
    assert result.strip() == expected, result
    error = checks.isolated(clients[rejected], folder, candidate, folder / "bad", reject=True)
    (folder / "rejection.log").write_text(error)
    assert "IR_BIND at /target/route:" in error and not (folder / "bad").exists(), error

    guarded = checks.isolated(routes.BIN / "vulstatic_consumer", folder, saved, folder / "guarded", "--detach")
    (folder / "guards.log").write_text(guarded)
    assert not saved.exists() and f"snapshot={expected}" in guarded, guarded
    for name in ("offline", "guarded"):
        checks.compare(folder / "ordinary", folder / name, route)
    # The guarded consumer produced identical files. Compile the independent
    # backend output and the regular reference separately and compare every event.
    reference, ordinary = simulate(folder, "ordinary", route)
    actual, offline = simulate(folder, "offline", route)
    routes.compare_stdout(actual, reference)
    result = {"ordinary": ordinary, "offline": offline, "guards": guarded.splitlines()[0],
              "candidate": expected, "rejected": rejected, "status": "PASS"}
    (folder / "run.json").write_text(json.dumps(result, indent=2) + "\n")
    print("A04", folder.name, result, flush=True)
    return actual


def run(work, jobs):
    print(f"A01-A04 evidence: {work}", flush=True)
    (work / "compiler.txt").write_text(subprocess.check_output([compiler(), "--version"], text=True))
    checks.linkage(routes.BIN, "vulstatic_consumer", "FULL", work)
    for profile in ("MODEL", "CORE"):
        with distribution(work, profile, jobs) as client:
            output = checks.isolated(client, work)
            if profile == "CORE":
                assert output.strip() == "Editable Valid IR_UNSUPPORTED", output
                (work / "assess.log").write_text(output)
            print("A02/A03", profile, "PASS", output.strip(), flush=True)

    with tempfile.TemporaryDirectory(dir=work) as temp:
        inputs = {case: Path(temp) / Path(case).parent.name for case in CASES}
        dynamic = Path(temp) / "generated"
        # Only the test harness knows this private executable. Leave the
        # frontend trap on the staticizer's PATH for all six invocations.
        converter = Path(temp) / "convert-unit"
        with distribution(work, "FRONTEND", jobs) as frontend:
            units.setup_dynamic(dynamic, frontend)
            shutil.copy(frontend, converter)
            for case, live in inputs.items():
                export(live, frontend, case)
        with distribution(work, "STATICIZER", jobs) as client:
            capture_dynamic(work, dynamic, converter, client)
            converter.unlink()
            shutil.rmtree(dynamic)
            for case, live in inputs.items():
                capture(work, live, case, client)
    assert not Path(temp).exists()
    # At this point no original project, producer distribution, Draft, package
    # binding, runtime, config or FULL publication is left in the handoff.
    with ExitStack() as stack:
        clients = {p: stack.enter_context(distribution(work, p, jobs)) for p in profiles.TARGETS}
        consume_dynamic(work, clients["STATIC_SIM"])
        with ThreadPoolExecutor(jobs) as pool:
            pending = {(case, route): pool.submit(consume, work, clients, case, route)
                       for case in CASES for route in routes.BACKENDS}
            for (case, route), future in pending.items():
                routes.compare_stdout(future.result(), pending[case, "sim"].result())
    if "circt" not in routes.BACKENDS:
        print("A04 circt SKIP (VUL_REGRESSION_CIRCT=0)", flush=True)
    print(f"A01-A04 PASS, {len(pending)} cross-process comparisons", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jobs", type=int, default=os.getenv("VUL_REGRESSION_JOBS", "4"))
    parser.add_argument("--work", type=Path, default=routes.BIN / "regression/static-isolation")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("expected positive --jobs")
    args.work.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="run-", dir=args.work.resolve()))
    try:
        run(work, args.jobs)
    except Exception:
        (work / "failure.log").write_text(traceback.format_exc())
        raise


if __name__ == "__main__":
    main()
