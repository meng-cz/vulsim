"""Authoring commands. The frontend owns package loading and specialization."""
import copy
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile

from vulcomp_common import BIN, write_json


def _resource(path):
    for root in (BIN, BIN.parent):
        if (root / path).exists():
            return root / path
    raise ValueError(f"missing toolchain resource {path}")


def _new_directory(args, Failure):
    dest = args.out
    if not dest or dest.exists() or dest.is_symlink():
        raise Failure("E_ARG", f"{args.action} requires a new output directory (-o)")
    return dest.resolve()


def _replay(args, Failure):
    """Deliberately bypass provider selection and caches, never implicit trust."""
    if not args.name or not args.script:
        raise Failure("E_ARG", "replay expects REQUEST --script SCRIPT --trust DIR -o OUT")
    script = args.script.resolve(strict=True)
    dest = _new_directory(args, Failure)
    if not script.is_file() or not any(script.is_relative_to(Path(root).resolve())
                                       for root in args.trust if root and not root.startswith("sha256:")):
        raise Failure("E_TRUST", "replay requires --trust for the reviewed script or its directory")
    timeout = 30 if args.timeout is None else args.timeout
    if timeout < 1:
        raise Failure("E_ARG", "--timeout must be positive")
    preview = json.loads(Path(args.name).read_text(encoding="utf-8"))
    sdk = _resource("sdk")
    sys.path.insert(0, str(sdk))
    try:
        from vulcomp_sdk import PROTOCOL_VERSION, Spec, Target
    finally:
        sys.path.pop(0)
    try:
        if not isinstance(preview, dict):
            raise ValueError("expected a request or inspect/explain JSON object")
        fixture = "operation" not in preview
        if fixture:
            target = dict(preview.get("target", {}))
            if args.backend or args.circt:
                target["backend"] = args.backend or "rtl"
            if args.circt is not None or args.backend or args.no_circt:
                target["route"] = "circt" if args.circt else "native"
            for key in ("vendor", "family", "release"):
                if getattr(args, key) is not None:
                    target[key] = getattr(args, key)
            spec = Spec.from_preview(preview, target=Target(**target))
        else:
            if any((args.backend, args.circt, args.no_circt, args.vendor, args.family, args.release is not None)):
                raise ValueError("a captured request already specifies its target")
            if preview["operation"] not in ("generate", "describe") or preview["protocol_version"] != PROTOCOL_VERSION:
                raise ValueError("expected a v1 generate or describe request")
            spec = Spec(preview)
        operation = spec.request["operation"]
        if operation == "generate" and not (spec.target and spec.module and spec.provider and spec.interface):
            raise ValueError("generate requires a target, module, provider and frozen interface")
        if operation == "describe" and "schema" not in spec.request:
            raise ValueError("describe requires schema")
    except (KeyError, TypeError, AttributeError, ValueError) as exc:
        raise Failure("E_ARG", f"invalid replay input: {exc}") from exc
    dest.mkdir(parents=True)
    work = dest / "work"
    work.mkdir()
    request = dest / "request.json"
    write_json(request, spec.request)
    if operation == "generate":
        output = dest / "generated"
        output.mkdir()
        result = output / "result.json"
    else:
        output = result = dest / "spec.json"
    command = [sys.executable, "-B", script] if script.suffix == ".py" else [script]
    command.extend(["--input", request, "--output", output])
    log = dest / "generator.log"
    env = dict(os.environ, PYTHONPATH=str(sdk), PYTHONDONTWRITEBYTECODE="1",
               PYTHONNOUSERSITE="1", PYTHONHASHSEED="0")
    with log.open("wb") as stream:
        proc = subprocess.Popen(command, cwd=work, env=env, start_new_session=True,
                                stdout=stream, stderr=subprocess.STDOUT)
        try:
            rc = proc.wait(timeout=timeout)
        except (subprocess.TimeoutExpired, KeyboardInterrupt) as exc:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            proc.wait()
            if isinstance(exc, KeyboardInterrupt):
                raise
            raise Failure("E_GENERATOR", f"timeout after {timeout}s, see {log}") from None
    if rc:
        raise Failure("E_GENERATOR", f"script exited {rc}, see {log}")
    try:
        response = json.loads(result.read_text(encoding="utf-8"))
        if not isinstance(response, dict) or response.get("protocol_version") != PROTOCOL_VERSION:
            raise ValueError("invalid protocol_version")
        if operation == "generate":
            if response.get("kind") not in ("sv", "vul", "cpp_model"):
                raise ValueError("unknown generator artifact kind")
            entry = (output / response["entry"]).resolve()
            if not entry.is_relative_to(output) or not entry.is_file():
                raise ValueError("missing or invalid entry")
        elif not isinstance(response.get("interface"), str):
            raise ValueError("missing interface")
    except (KeyError, TypeError, ValueError, OSError) as exc:
        raise Failure("E_GENERATOR", f"invalid response {result}: {exc}, see {log}") from exc
    return {"operation": operation, "fixture": fixture, "request": str(request), "result": str(result),
            "log": str(log), "response": response}


def _swap(args, packages, source, core):
    """Replace one selection while retaining resolved dependencies and priority."""
    replacement = copy.copy(args)
    replacement.name = None
    replacement.component = [str(source)]
    replacement.component_lib = []
    [candidate] = core(replacement, "list")
    replacement.name = candidate["module"]
    replacement.component.extend(p["source"] for p in packages
                                 if p["module"] not in (args.name, replacement.name))
    return replacement


def _by_name(items):
    return {item["name"]: item for item in items}


def _backends(manifest):
    if "implementations" in manifest:
        return {target for rule in manifest["implementations"] for target in rule["backend"]}
    if "simulation" in manifest:
        return {"sim", "rtl"} if "rtl" in manifest else {"sim"}
    if "interface" in manifest:
        return {"sim", "rtl"}.intersection(manifest)
    return {"sim", "rtl"}  # single-file


def _compare(old, new, before, after):
    """Compare existing callers against the candidate in this binding only."""
    changes = []

    def change(path, left, right, level="breaking"):
        if left != right:
            changes.append({"path": path, "before": left, "after": right, "severity": level})

    def compare(path, left, right, additions="compatible"):
        for key in sorted(left.keys() | right.keys()):
            change(f"{path}.{key}", left.get(key), right.get(key),
                   additions if key not in left else "breaking")

    change("module", old["module"], new["module"])
    left, right = _backends(old["manifest"]), _backends(new["manifest"])
    change("backends", sorted(left), sorted(right), "breaking" if left - right else "compatible")
    left, right = _by_name(old["schema"]), _by_name(new["schema"])
    for key in sorted(left.keys() | right.keys()):
        path = f"schema.{key}"
        if key not in left or key not in right:
            change(path, left.get(key), right.get(key),
                   "compatible" if key in right and not right[key]["required"] else "breaking")
            continue
        a, b = left[key], right[key]
        for field in ("kind", "required", "options", "default"):
            level = "breaking"
            if field in ("required", "default") and a["required"] and not b["required"]:
                level = "compatible"
            if field == "options" and b[field][:len(a[field])] == a[field]:
                level = "compatible"
            change(f"{path}.{field}", a.get(field), b.get(field), level)
    if after is None:
        return changes
    a, b = before["spec"], after["spec"]
    for group in ("services", "requests", "queries", "async_ports"):
        # Adding an outbound request or async channel requires a new connection.
        compare(f"spec.{group}", _by_name(a[group]), _by_name(b[group]),
                "compatible" if group in ("services", "queries") else "breaking")
    for group in ("values", "types"):
        compare(f"exports.{group}", before["exports"][group], after["exports"][group])
    compare("type_table", before["type_table"], after["type_table"])
    compare("timing", a["timing"], b["timing"], "review")
    return changes


def _compat(args, core, Failure):
    if not args.against:
        raise Failure("E_ARG", "compat requires --against PATH_TO_OLD_PACKAGE")
    new = core(args, "info")
    previous = _swap(args, core(args, "list"), args.against.resolve(strict=True), core)
    old = core(previous, "info")
    # An explicit target also asks whether at least one provider still
    # matches the selected configuration. Do not invoke generate here.
    action = "explain" if args.backend or args.circt else "inspect"
    before = core(previous, action)
    if not before["complete"]:
        raise Failure("E_INTERFACE", "baseline needs a complete specialization")
    try:
        after = core(args, action)
        if not after["complete"]:
            raise Failure("E_INTERFACE", "candidate needs a complete specialization")
    except Failure as exc:
        if exc.code not in ("E_INTERFACE", "E_ARG", "E_CONSTRAINT", "E_TYPE", "E_BIND", "E_PROVIDER"):
            raise
        changes = _compare(old, new, before, None)
        changes.append({"path": "provider" if exc.code == "E_PROVIDER" else "binding",
                        "severity": "breaking", "code": exc.code,
                        "message": str(exc)})
    else:
        changes = _compare(old, new, before, after)
    breaking = any(item["severity"] == "breaking" for item in changes)
    bump = "major" if breaking else "minor" if changes else "patch"
    report = {"compatible": not breaking, "scope": "selected binding", "module": args.name,
              "from": old["version"], "to": new["version"], "changes": changes,
              "suggested_bump": bump, "binding": {"parameters": before["parameters"],
                  "options": before["options"], "types": {k: v["name"] for k, v in before["types"].items()}}}
    if action == "explain":
        report["target"] = before["target"]
    match = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)", old["version"])
    if match:
        major, minor, patch = map(int, match.groups())
        report["suggested_version"] = {"major": f"{major + 1}.0.0", "minor": f"{major}.{minor + 1}.0",
                                       "patch": f"{major}.{minor}.{patch + 1}"}[bump]
    return report


def _migrate(args, core, Failure):
    dest = _new_directory(args, Failure)
    info = core(args, "info")
    source = Path(info["source"]).resolve()
    if source.suffix == ".vul" and source.is_file():
        raise Failure("E_ARG", "a single-file component has no manifest to migrate")
    if dest.is_relative_to(source):
        raise Failure("E_ARG", "migration output must be outside the source package")
    manifest = info["manifest"]
    legacy = "simulation" in manifest
    warnings = []
    manifest["version"] = info["version"] if args.version is None else args.version
    if legacy:
        # The legacy loader already resolved private modules, recursive files
        # and precedence. Preserve these explicitly in the new format.
        manifest.pop("simulation")
        manifest.pop("rtl", None)
        manifest["interface"] = "interface.vul"
        manifest["interface_headers"] = ["header.uh"]
        manifest["implementations"] = core(args, "legacy-rules")
        preview = core(args, "inspect")
        interface = preview["spec"]
        for rule in manifest["implementations"]:
            if rule["kind"] != "sv":
                continue
            rule["parameters"] = {p: p for p in preview["parameters"]}
            if interface["requests"] and "dependencies" not in interface["timing"]:
                # Preserve conservative legacy caller edges. A tick-only
                # producer has no services, but still needs a valid summary.
                requests = sorted(_by_name(interface["requests"]))
                calls = {s: requests for s in _by_name(interface["services"])}
                rule["dependencies"] = {"calls": calls or {"tick": requests}, "combinational": {}}
                warnings.append(f'{rule["id"]}: review inferred REQUEST callers and combinational paths')
        if any(r["kind"] == "sv" for r in manifest["implementations"]):
            warnings.append("run validate --backend rtl for each supported binding to check external SV")
    elif "sim" in manifest or "rtl" in manifest:
        manifest["implementations"] = [{"id": side, "backend": [side], "source": manifest.pop(side),
                                         "kind": "vul" if side == "sim" else "sv"}
                                        for side in ("sim", "rtl") if side in manifest]
    packages = core(args, "list")
    inventory = core(args, "inventory") if source.is_dir() else None
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent, prefix=".vulcomp-migrate-") as tmp:
        stage = Path(tmp) / "package"
        if source.is_dir():
            # Reuse the inventory selected by pack, including its cache exclusions.
            for name in inventory["files"]:
                target = stage / name
                target.parent.mkdir(exist_ok=True, parents=True)
                shutil.copy2(source / name, target)
        else:
            core(args, "unpack", output=stage)
        write_json(stage / "manifest.json", manifest)
        candidate = _swap(args, packages, stage, core)
        validated = core(candidate, "inventory")
        if legacy:
            updated = core(candidate, "inspect")
            for key in ("spec", "types", "type_table", "parameters", "options", "exports"):
                if preview[key] != updated[key]:
                    raise Failure("E_INTERFACE", f"migration changed {key} in the selected binding")
        if dest.exists() or dest.is_symlink():
            raise Failure("E_ARG", f"destination exists: {dest}")
        stage.rename(dest)
    return {"module": info["module"], "directory": str(dest), "legacy": legacy, "from": info["version"],
            "to": manifest["version"], "digest": validated["digest"], "warnings": warnings}


def _snippet(label, prefix, body):
    return {"label": label, "prefix": prefix, "body": body}


def _completions(preview):
    name = preview["component"]
    child = "${1:dut}"
    args = [name, child]
    for i, param in enumerate(preview["schema"], start=2):
        kind, key = param["kind"], param["name"]
        macro = {"option": "OPTION", "type": "TYPE"}.get(kind, "PARAM")
        if kind == "type":
            value = preview["types"][key]["name"]
        elif kind == "option":
            value = preview["options"][key]
        else:
            value = str(preview["parameters"][key]).lower()
        args.append(f"{macro}({key})=${{{i}:{value}}}")
    yield _snippet(name, f"vul-{name}", f'CHILD_INSTANCE({", ".join(args)});')
    for group, macro in (("types", "TYPEOF"), ("values", "VALUEOF")):
        for key in preview["exports"][group]:
            yield _snippet(f"{name}.{key}", f"vul-{name}-{key}", f"{macro}({child}, {key})")
    interface = preview["spec"]
    for service in interface["services"]:
        key = service["name"]
        args = [child, key, f"${{2:call_{key}}}"]
        if service["dimensions"]:
            args.append("dims=" + json.dumps(service["dimensions"]))
        args.extend(f'{a["direction"]}({a["type"]}) {a["name"]}' for a in service["arguments"])
        yield _snippet(f"{name}.{key}", f"vul-{name}-{key}", f'USE_CHILD_SERVICE({", ".join(args)});')
    for query in interface["queries"]:
        key = query["name"]
        yield _snippet(f"{name}.{key}", f"vul-{name}-{key}",
                       f'USE_CHILD_QUERY({child}, {key}, ${{2:read_{key}}}, {query["type"]});')
    for request in interface["requests"]:
        key = request["name"]
        yield _snippet(f"{name}.{key}", f"vul-{name}-{key}", f"CONNECT_CR_R({child}, {key}, ${{2:{key}}});")
    for port in interface["async_ports"]:
        key = port["name"]
        yield _snippet(f"{name}.{key}", f"vul-{name}-{key}",
                       f'CONNECT_ASYNCQUEUE({child}.{key}, ${{2:queue}}.{port["direction"]});')


def _ide_config(args, core, Failure):
    settings = {"json.schemas": [{"fileMatch": ["**/manifest.json"],
                                  "url": _resource("doc/component/manifest.schema.json").as_uri()}],
                "python.analysis.extraPaths": [str(_resource("sdk"))]}
    items = (_completions(core(args, "inspect")) if args.name else
             [_snippet("VUL component", "vul-child", "CHILD_INSTANCE(${1:Template}, ${2:dut});")])
    snippets = {item["label"]: {"prefix": item["prefix"], "body": item["body"]} for item in items}
    if args.out:
        dest = _new_directory(args, Failure)
        dest.mkdir(parents=True)
        write_json(dest / "settings.json", settings)
        write_json(dest / "vulcomp.code-snippets", snippets)
    return {"settings": settings, "snippets": snippets}


def diagnostic_report(args, stage, exc):
    message = str(exc)
    item = {"code": exc.code, "message": message, "severity": "error"}
    # VUL source positions come from the frontend. Do not invent a line
    # number for a manifest loaded from an archive or an ambiguous key.
    match = re.search(r"([^\n:]*?\.(?:vul|uh|py|sv)):(\d+)(?::(\d+))?", message)
    if match:
        source = match[1].rsplit(" at ", 1)[-1]
        item.update(file=source, line=int(match[2]), column=int(match[3] or 1))
    else:
        sources = re.findall(r"from file '([^'\n]+)'", message)
        line = re.search(r"\bLine (\d+)(?::(\d+))?", message)
        if line and sources:
            item.update(file=sources[-1], line=int(line[1]), column=int(line[2] or 1))
    roots = re.findall(r"\[(?:indexing|loading) component ([^\n]+)\]", message)
    if roots and "manifest.json" in message:
        file = Path(roots[-1]) / "manifest.json"
        if file.is_file():
            item["file"] = str(file)
            line = re.search(r"parse error at line (\d+), column (\d+)", message)
            if line:
                item.update(line=int(line[1]), column=int(line[2]))
    match = re.search(r"manifest\.json (\$\.[^:\s]+)", message)
    if match:
        item["path"] = match[1]
        field = match[1].split(".")[-1]
        if "file" in item:
            file = Path(item["file"])
            text = file.read_text(encoding="utf-8")
            positions = list(re.finditer(re.escape(json.dumps(field)) + r"\s*:", text))
            if len(positions) == 1:
                start = positions[0].start()
                item.update(line=text.count("\n", 0, start) + 1, column=start-text.rfind("\n", 0, start))
    return {"module": args.name, "stage": stage, "diagnostics": [item]}


def _ide(args, core, Failure):
    if args.ide_mode == "config":
        return _ide_config(args, core, Failure)
    if args.ide_mode == "complete":
        preview = core(args, "inspect")
        return {"module": args.name, "schema": preview["schema"], "items": list(_completions(preview))}
    stage = "validate" if args.backend or args.circt else "inspect"
    try:
        result = core(args, stage)
    except Failure as exc:
        return diagnostic_report(args, stage, exc)
    return {"module": args.name, "stage": stage, "diagnostics": [], "complete": result.get("complete"),
            "semantic_key": result["semantic_key"]}


def dispatch(args, core, Failure):
    if args.action == "replay":
        return _replay(args, Failure)
    return {"compat": _compat, "migrate": _migrate, "ide": _ide}[args.action](args, core, Failure)
