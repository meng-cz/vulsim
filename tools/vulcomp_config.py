"""Portable, unevaluated bindings. CLI bindings override matrix cases and saved defaults."""
import copy
import itertools
import json
import os
from pathlib import Path
from vulcomp_common import Failure, write_json

KINDS = {"parameters": "param", "types": "type", "options": "option"}
TARGETS = {"backend", "vendor", "family", "release", "circt"}
ROUTES = ("sim", "rtl", "circt")


def require_keys(value, names, where):
    if not isinstance(value, dict):
        raise Failure("E_ARG", f"{where} must be an object")
    invalid = value.keys() - set(names)
    if invalid:
        raise Failure("E_ARG", f"unknown {where} field {sorted(invalid)[0]}")


def expression(v):
    if isinstance(v, bool):
        return str(v).lower()
    if isinstance(v, (str, int)) and str(v).strip():
        return str(v)
    raise Failure("E_ARG", f"invalid binding expression {v!r}")


def bindings(args):
    result = {}
    seen = set()
    for kind, flag in KINDS.items():
        values = result[kind] = {}
        for item in getattr(args, flag):
            name, sep, value = item.partition("=")
            name = name.strip()
            if not sep or not name or not value.strip() or name in seen:
                raise Failure("E_ARG", f"invalid or duplicate binding {item}")
            seen.add(name)
            values[name] = value.strip()
    return result


def overlay(args, layer):
    for kind, flag in KINDS.items():
        values = layer.get(kind, {})
        if not isinstance(values, dict):
            raise Failure("E_ARG", f"{kind} must be an object")
        current = {x.partition("=")[0].strip(): x.partition("=")[2] for x in getattr(args, flag)}
        merged = {k: expression(v) for k, v in values.items()}
        merged.update(current)
        setattr(args, flag, [f"{k}={v}" for k, v in merged.items()])


def read_file(args):
    # Report validation and binding must use the same file and relative paths.
    if not hasattr(args, "_config_file"):
        path = args.config.resolve()
        args._config_file = path, json.loads(path.read_text())
    return args._config_file


def header_paths(path, data):
    headers = data.get("headers", [])
    if not isinstance(headers, list) or any(not isinstance(h, str) for h in headers):
        raise Failure("E_ARG", "headers must be an array of paths")
    return [str((path.parent / h).resolve()) for h in headers]


def load(args):
    args.cli_bindings = bindings(args)
    args.overrides = {k: "cli" for group in args.cli_bindings.values() for k in group}
    if args.config:
        path, data = read_file(args)
        require_keys(data, {*KINDS, "format_version", "module", "target", "headers", "instance"}, "config")
        if type(data.get("format_version", 1)) is not int or data.get("format_version", 1) != 1:
            raise Failure("E_ARG", "unsupported config version")
        if "module" in data and data["module"] != args.name:
            raise Failure("E_ARG", f"config specifies {data['module']}, expected {args.name}")
        target = data.get("target", {})
        require_keys(target, TARGETS, "target")
        for key, value in target.items():
            if not isinstance(value, bool if key in ("release", "circt") else str):
                raise Failure("E_ARG", f"invalid target.{key}")
        if args.backend or args.circt or args.all_backends or args.action == "diff" or args.level == "equivalence":
            target = {k: v for k, v in target.items() if k not in ("backend", "circt")}
        elif args.no_circt:
            target.pop("circt", None)
        for key, value in target.items():
            if getattr(args, key) is None:
                setattr(args, key, value)
        args.header = list(dict.fromkeys(header_paths(path, data) +
                                         [str(Path(h).resolve()) for h in args.header]))
        if "instance" in data and not isinstance(data["instance"], str):
            raise Failure("E_ARG", "instance must be a path")
        if args.instance is None:
            args.instance = data.get("instance")
        overlay(args, data)
    args.release = bool(args.release)
    args.circt = bool(args.circt)
    if args.instance is not None and not args.instance.strip():
        raise Failure("E_ARG", "empty --instance cannot select a specific instance")
    for group in bindings(args).values():
        for name in group:
            args.overrides.setdefault(name, "config")


def annotate(args, result):
    # Paths into a transient extraction must stay meaningful after cleanup.
    extracted = getattr(args, "extracted", None)

    def display(file):
        if extracted and Path(file).is_relative_to(extracted):
            return f"{args.archive}!/{Path(file).relative_to(extracted)}"
        return str(file)

    for name, entry in result.get("binding_trace", {}).items():
        if extracted:
            for record in (entry, entry.get("replaces"), entry.get("declaration")):
                if record and record.get("location", {}).get("file"):
                    record["location"]["file"] = display(record["location"]["file"])
        if entry["origin"] != "cli":
            continue
        layer = entry["layer"] = args.overrides.get(name, "cli")
        if layer != "cli":
            entry["input_file"] = display(getattr(args, layer).resolve())


def save(args):
    data = {"format_version": 1, "module": args.name, **bindings(args),
            "headers": [os.path.relpath(Path(h).resolve(), args.out.resolve().parent) for h in args.header],
            "target": {k: getattr(args, k) for k in sorted(TARGETS) if getattr(args, k) is not None}}
    if args.instance:
        data["instance"] = args.instance
    write_json(args.out, data)


def array(items, label):
    if not isinstance(items, list) or not items:
        raise Failure("E_ARG", f"{label} must be a non-empty array")
    return items


def validate_layer(data, kinds):
    seen = set()
    for kind in KINDS:
        require_keys(data.get(kind, {}), kinds, kind)
        for name in data.get(kind, {}):
            if name in seen:
                raise Failure("E_ARG", f"duplicate matrix binding {name}")
            if kind != "parameters" and kind != kinds[name]:
                raise Failure("E_ARG", f"{name} belongs in {kinds[name]}")
            seen.add(name)


def matrix(args, path, schema, routes):
    data = json.loads(path.read_text())
    keys = {*KINDS, "seeds", "backends", "cycles"}
    require_keys(data, {*keys, "cases"}, "matrix")
    kinds = {p["name"]: {"type": "types", "option": "options"}.get(p["kind"], "parameters") for p in schema}
    validate_layer(data, kinds)
    axes = [(kinds[name], name, array(values, name)) for kind in KINDS
            for name, values in data.get(kind, {}).items()]
    jobs = {}
    for case in array(data.get("cases", [{}]), "cases"):
        require_keys(case, {*keys, "name"}, "case")
        validate_layer(case, kinds)
        if "name" in case and not isinstance(case["name"], str):
            raise Failure("E_ARG", "matrix case name must be a string")
        selected = array(case.get("backends", data.get("backends", routes)), "backends")
        if any(r not in ROUTES for r in selected):
            raise Failure("E_PROVIDER", f"invalid matrix routes {selected}")
        selected = [r for r in ROUTES if r in selected and not (args.no_circt and r == "circt")]
        if args.backend or args.circt:
            selected = [r for r in selected if r in routes]
        if not selected or (args.level == "equivalence" and len(selected) < 2):
            raise Failure("E_ARG", "matrix target selection is empty or lacks a comparison backend")
        seeds = array(case.get("seeds", data.get("seeds", [args.seed])), "seeds")
        cycles = case.get("cycles", data.get("cycles", args.cycles))
        if args.seed_override:
            seeds = [args.seed]
        if args.cycles_override:
            cycles = args.cycles
        if type(cycles) != int or cycles <= 0 or any(type(n) != int or not 0 <= n < 2**64 for n in seeds):
            raise Failure("E_ARG", "expected positive cycles and unsigned 64-bit seeds")
        for combination in itertools.product(*(values for _, _, values in axes)):
            variant = copy.copy(args)
            variant.overrides = args.overrides.copy()
            variant.matrix = path
            values = bindings(args)
            for (kind, name, _), value in zip(axes, combination):
                values[kind][name] = expression(value)
                variant.overrides[name] = "matrix"
            for kind in KINDS:
                for name, value in case.get(kind, {}).items():
                    values[kinds[name]][name] = expression(value)
                    variant.overrides[name] = "matrix"
            for kind, flag in KINDS.items():
                values[kind].update(args.cli_bindings[kind])
                for name in args.cli_bindings[kind]:
                    variant.overrides[name] = "cli"
                setattr(variant, flag, [f"{n}={v}" for n, v in sorted(values[kind].items())])
            bindings(variant)
            variant.cycles = cycles
            key = (json.dumps(values, sort_keys=True), tuple(selected), cycles)
            if key not in jobs:
                jobs[key] = (variant, selected, [], [])
            labels = jobs[key][3]
            if case.get("name") and case["name"] not in labels:
                labels.append(case["name"])
            for seed in seeds:
                if seed not in jobs[key][2]:
                    jobs[key][2].append(seed)
    return list(jobs.values())
