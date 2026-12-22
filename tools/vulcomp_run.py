"""Layered checks, build-once test runs and ordered cross-backend comparisons."""
from concurrent.futures import ThreadPoolExecutor
import copy
import filecmp
from itertools import zip_longest
import json
from pathlib import Path
import re
import shlex
import subprocess

from vulcomp_common import BIN, LEVELS, Failure, core, environment, options, write_json
from vulcomp_config import annotate, bindings, matrix

# Only these reviewed package contents are authorized for their bundled
# self-tests. Editing a single byte requires --trust, even on a warm cache.
REVIEWED_TESTS = {
    "BankedMemory": "51e4620c49f5f0c18418b62faf8ff7c484fa7cdad8cdf5f7acda483f619610ed",
    "ReductionTree": "d6fc10b48d7e39f05ffe70db9906139cead02f993093bb6b622b2352e382ca7a",
    "GeneratedCounter": "ea1cf40e80195be6026f2444fc8b13c090fa4f90460bccc27c2b54d45c7d7222",
}


def validation(level=None, failed=None):
    passed = LEVELS.index(level) if level else -1
    return {name: "FAIL" if name == failed else "PASS" if i <= passed else "NOT_RUN"
            for i, name in enumerate(LEVELS)}


def diagnostics(log, root):
    """Translate compiler and runtime locations through generated .dbgmap files."""
    mapped = []
    for entry in re.finditer(r"(?m)^(?:%Error[^:]*: )?(.+?):(\d+):(?:(\d+):)?[ \t]*(.+)$", log):
        filename, line, col, msg = entry.groups()
        path = (root / filename).resolve()
        if filename == "../VulTestMain.cpp":
            path = root / "VulTestMain.cpp"
        location = {"file": filename, "line": int(line), "column": int(col or 0), "message": msg}
        mapping = Path(str(path) + ".dbgmap")
        if mapping.is_relative_to(root) and mapping.is_file():
            with mapping.open(errors="replace") as src:
                for row in src:
                    if row.startswith(line + " "):
                        source, number, column = row.split(" ", 1)[1].rsplit(None, 2)
                        location.update(generated=dict(location), file=source, line=int(number), column=int(column))
                        break
        mapped.append(location)
        if len(mapped) == 16:
            break
    return mapped


def execute(args, command, route, stage, log, *, cwd=None, **extra):
    env = environment(args)
    env.update(extra)
    with log.open("wb") as stream:
        proc = subprocess.run(command, env=env, cwd=cwd, stdout=stream, stderr=subprocess.STDOUT)
    if proc.returncode == 0:
        return
    with log.open("rb") as stream:
        # Keep the first diagnostics even if a compiler emits a huge template backtrace.
        text = stream.read(16384).decode(errors="replace")
        if log.stat().st_size > 16384:
            stream.seek(max(16384, log.stat().st_size - 4096))
            text += "\n...\n" + stream.read().decode(errors="replace")
    errors = re.findall(r"\bE_[A-Z_]+\b", text)
    fallback = {"behavior": "E_TEST", "compile": "E_COMPILE"}.get(stage, "E_INTERFACE")
    mapped = diagnostics(text, args.work / route)
    source = next((item for item in mapped if "generated" in item), None)
    where = f"{source['file']}:{source['line']}: " if source else ""
    raise Failure(errors[-1] if errors else fallback, f"{where}{route} {stage} failed ({proc.returncode})\n{text}",
                  stage=stage, backend=route, diagnostics=mapped, invocation=shlex.join(map(str, command)))


def compile_probe(args, info):
    """Generate a parent that consumes child requests. It never executes user test code."""
    preview = core(args, "inspect")
    if not preview["complete"]:
        raise Failure("E_BIND", "supply --main to resolve context-dependent ports", stage="interface")
    top = [f"CHILD_INSTANCE({info['module']}, dut);"]
    test = ['TOP("VulProbe.vul");']
    for port in preview["spec"]["requests"]:
        name = port["name"]
        parts = [f"probe_{name}"]
        if port["dimensions"]:
            parts.append("dims=[" + ",".join(map(str, port["dimensions"])) + "]")
        arguments = [f"{p['direction']}({p['type']}) {p['name']}" for p in port["arguments"]]
        if port["handshake"]:
            parts.append("handshake=true")
        top += [f"REQUEST({', '.join(parts + arguments)});", f"CONNECT_CR_R(dut, {name}, probe_{name});"]
        if port["handshake"]:
            parts[-1] = "ready=true"
        test.append(f"SERVICE({', '.join(parts + arguments)}) {{}}")
    test.append("SIMULATION() { sim_nextcycle(); }")
    parent = args.work / "probe"
    parent.mkdir(exist_ok=True)
    (parent / "VulProbe.vul").write_text("\n".join(top) + "\n")
    main = parent / "Main.utb"
    main.write_text("\n".join(test) + "\n")
    return main


def harness(args, info):
    if args.main:
        return args.main.resolve()
    if args.level == "compile" and not args.instance:
        return compile_probe(args, info)
    origin = Path(info["source"])
    test = info["manifest"].get("test")
    if not test:
        raise Failure("E_ARG", "supply --main path/Main.utb or declare test in manifest.json")
    if origin.is_file():
        # The archive may already contain the exact .uh named by a
        # configuration saved before packing. Treat it as one header,
        # while still reporting declarations from divergent copies.
        origin = args.extracted
        if args.header:
            headers = [Path(h).resolve() for h in args.header]
            for bundled in origin.rglob("*.uh"):
                parts = bundled.relative_to(origin).parts
                for index, local in enumerate(headers):
                    if local.parts[-len(parts):] == parts and filecmp.cmp(local, bundled, shallow=False):
                        headers[index] = bundled
            args.header = list(map(str, headers))
    main = (origin / test).resolve()
    if not main.is_relative_to(origin) or not main.is_file():
        raise Failure("E_ARG", f"missing test inside the package: {test}")
    return main


def generate(args, info, main, route, report_only=False):
    out = args.work / route
    report = args.work / (route + ".json")
    sim = route == "sim"
    command = [BIN / ("vulsimgen" if sim else "vulrtlgen"),
               "-m", main, "-o", out, "-l", BIN / "vullib",
               "--test-component", info["module"], "--report", report, *options(args)]
    if args.release:
        command.append("--test-release")
    if route == "circt":
        command.append("--circt")
    if args.instance:
        command += ["--instance", args.instance]
    if report_only:
        command.append("--report-only")
    execute(args, command, route, "elaboration", args.work / (route + "-generate.log"))
    build = json.loads(report.read_text())
    if (build["backend"], build["route"], build["release"]) != (
            "sim" if sim else "rtl", "circt" if route == "circt" else "native", args.release):
        raise Failure("E_BIND", f"{route} built a different target than requested")
    rows = [row for row in build["instances"]
            if row["component"] == info["module"] and row.get("selected", True)
            and row.get("package_digest") == info["digest"] and row.get("package_source") == info["source"]]
    if not rows:
        raise Failure("E_BIND", f"{route} did not instantiate {info['module']} from {info['source']} "
                      f"with digest {info['digest']}")
    for row in rows:
        annotate(args, row)
    return rows


def event_lines(log):
    with log.open(errors="replace") as stream:
        for line in stream:
            if line.startswith("EVENT "):
                yield line.rstrip("\r\n")


def compare(module, seed, reference, route, logs):
    history = []
    for index, (left, right) in enumerate(zip_longest(event_lines(logs[reference]), event_lines(logs[route]))):
        if left != right:
            raise Failure("E_TIMING", f"{module} seed={seed} event {index} {reference} {left} vs {route} {right}",
                          stage="equivalence", seed=seed, event=index, previous=history,
                          difference={reference: left, route: right})
        history = (history + [left])[-3:]


def build_and_run(args, info, routes, seeds):
    level = args.level
    main = harness(args, info)
    result = {"module": args.name, "backends": routes, "release": args.release,
              "digest": info["digest"], "instances": {}, "status": "PASS",
              "validation": validation(level), "builds": 0}
    reference = None
    for route in routes:
        out = args.work / route
        rows = generate(args, info, main, route, level == "elaboration")
        if level == "elaboration":
            result["instances"][route] = rows
            if len(rows) == 1 and len(routes) == 1:
                result.update(rows[0])
            continue
        fields = ("path", "provider", "kind", "semantic_key", "parameters", "types", "options", "derived",
                  "selected", "binding_trace")
        result["instances"][route] = [{k: row[k] for k in fields if k in row} for row in rows]
        actual = {row["path"]: row["semantic_key"] for row in rows}
        if reference is None:
            reference = actual
        elif reference != actual:
            path = next(p for p in sorted(reference.keys() | actual.keys()) if reference.get(p) != actual.get(p))
            raise Failure("E_BIND", f"{args.name} at {path} differs between {routes[0]} and {route}",
                          stage="elaboration", bindings={routes[0]: reference.get(path), route: actual.get(path)})
        execute(args, ["bash", out / ("build.sh" if route == "sim" else "run.sh")],
                route, "compile", args.work / (route + "-build.log"), VULCOMP_DRIVER_MODE="build")
        result["builds"] += 1
    if level in ("elaboration", "compile"):
        return result
    runs = []
    for seed in seeds:
        logs, counts = {}, {}
        for route in routes:
            out = args.work / route
            log = logs[route] = args.work / f"{route}-{seed}.log"
            command = [out / main.stem] if route == "sim" else ["bash", out / "run.sh"]
            try:
                execute(args, command, route, "behavior", log, cwd=out, VUL_SEED=str(seed),
                        VUL_CYCLES=str(args.cycles), VULCOMP_DRIVER_MODE="run")
            except Failure as error:
                error.details["seed"] = seed
                raise
            counts[route] = sum(1 for _ in event_lines(log))
            if level == "equivalence":
                if not counts[route]:
                    raise Failure("E_TIMING", f"{route} produced no EVENT records", stage=level, seed=seed)
                if route != routes[0]:
                    compare(args.name, seed, routes[0], route, logs)
        runs.append({"seed": seed, "cycles": args.cycles, "events": counts})
    result.update(seed=seeds[0], runs=runs, events=sum(row["events"][routes[0]] for row in runs),
                  timing_evidence="compared_events" if level == "equivalence" else "test_executed")
    return result


def select(args, route):
    variant = copy.copy(args)
    variant.backend = "sim" if route == "sim" else "rtl"
    variant.circt = route == "circt"
    return variant


def check(args, info, routes, seeds):
    level = args.level
    try:
        if level == "schema":
            return dict(info, validation=validation(level), status="PASS")
        if level in ("interface", "elaboration") and not (args.main or args.instance):
            results = {}
            for route in routes:
                action = "inspect" if level == "interface" else "validate"
                results[route] = core(select(args, route), action)
                annotate(args, results[route])
                if not results[route]["complete"]:
                    raise Failure("E_BIND", "incomplete interface, specify --main for elaboration", stage="interface")
            result = results[routes[0]] if len(results) == 1 else {"targets": results}
            return dict(result, validation=validation(level), status="PASS")
        if level == "interface":
            raise Failure("E_ARG", "a concrete test instance requires --level elaboration or higher")
        return build_and_run(args, info, routes, seeds)
    except Failure as error:
        stage = error.details.get("stage")
        if error.code in ("E_CONSTRAINT", "E_TYPE") and stage in ("validate", "elaboration"):
            stage = "interface"
        if stage not in LEVELS:
            stage = {"inspect": "interface", "validate": "elaboration"}.get(stage, "elaboration")
        previous = LEVELS.index(stage) - 1
        error.details.update(stage=stage, validation=validation(LEVELS[previous] if previous >= 0 else None, stage))
        raise


def default_routes(args, info):
    if args.level == "equivalence":
        return ["sim", "rtl"] + ([] if args.no_circt else ["circt"])
    if args.all_backends:
        return ["sim", "rtl"] + ([] if args.no_circt else ["circt"])
    if args.action in ("check", "pack") and not args.backend:
        return info["backends"] or ["sim"]
    return ["circt" if args.circt else args.backend or "sim"]


def run(args):
    try:
        info = core(args, "info")
    except Failure as error:
        error.details.update(stage="schema", validation=validation(failed="schema"))
        raise
    if args.action in ("configure", "explain"):
        args.level = "elaboration"
    if args.level in ("behavior", "equivalence") and not args.main and REVIEWED_TESTS.get(args.name) == info["digest"]:
        args.trust = args.trust + ["sha256:" + info["digest"]]
    routes = default_routes(args, info)
    origin = Path(info["source"])
    needs_test = not args.main and (args.instance or args.level in ("behavior", "equivalence"))
    if origin.is_file() and origin.suffix == ".vulcomp" and (args.matrix is True or needs_test):
        # Share read-only inputs across variants. Keep generated objects and
        # logs in separate per-case workspaces.
        args.archive = origin
        args.extracted = args.work / "package"
        core(args, "unpack", output=args.extracted)
    if not args.matrix:
        return check(args, info, routes, [args.seed])
    path = args.matrix
    if path is True:
        root = Path(info["source"])
        if root.is_file() and root.suffix == ".vul":
            raise Failure("E_ARG", "single-file components require an explicit --matrix PATH")
        if root.is_file():
            root = args.extracted
        path = root / "tests/matrix.json"
    jobs = matrix(args, path, info["schema"], routes)

    def worker(pair):
        index, (variant, targets, seeds, labels) = pair
        variant.work = args.work / f"case-{index+1}"
        variant.work.mkdir()
        record = {"name": labels[0] if labels else str(index+1), "labels": labels,
                  "inputs": bindings(variant), "seeds": seeds, "cycles": variant.cycles, "backends": targets}
        try:
            record.update(check(variant, info, targets, seeds))
        except (Failure, OSError, ValueError) as error:
            record.update(status="FAIL", error={"code": getattr(error, "code", "E_ARG"), "message": str(error)},
                          **getattr(error, "details", {}))
            # Keep a minimal reproduction input even when the workspace
            # will be discarded. It can be passed straight to --matrix.
            record["reproduce"] = {"cases": [{**record["inputs"], "cycles": variant.cycles,
                                                 "seeds": [record["seed"]] if "seed" in record else seeds,
                                                 "backends": targets}]}
            if args.keep_on_failure:
                write_json(variant.work / "reproduce.json", record["reproduce"])
                record["work_dir"] = str(variant.work)
                write_json(variant.work / "failure.json", record)
        return record

    with ThreadPoolExecutor(max_workers=args.jobs) as executor:
        rows = list(executor.map(worker, enumerate(jobs)))
    failed = [row for row in rows if row["status"] == "FAIL"]
    providers = {route: sorted({row["provider"] for case in rows
                                for row in case.get("instances", {}).get(route, [])})
                 for route in sorted({r for case in rows for r in case["backends"]})}
    label = str(origin) + "!/tests/matrix.json" if args.matrix is True and origin.is_file() else str(path)
    result = {"module": args.name, "matrix": label, "cases": rows, "providers": providers,
              "passed": len(rows) - len(failed), "failed": len(failed),
              "builds": sum(row.get("builds", 0) for row in rows),
              "status": "FAIL" if failed else "PASS"}
    if failed:
        result["error"] = failed[0]["error"]
    return result
