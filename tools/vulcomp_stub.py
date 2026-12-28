"""Generate independent VUL and SystemVerilog bodies from the public declaration tree."""
import difflib
import json
import os
import tempfile
from pathlib import Path

from vulcomp_common import stub_payload


STATE = ".vulcomp-stubs.json"


def _vul(entries, interface=False, indent="", bodies=None):
    for entry in entries:
        kind = entry["kind"]
        sig = f"{kind}({', '.join(entry['args'])})"
        if kind == "WHEN":
            yield f"{indent}{sig} {{"
            yield from _vul(entry["body"], interface, indent + "    ", bodies)
            yield indent + "}"
        elif interface:
            yield f"{indent}{sig};"
        elif kind in ("SERVICE", "QUERY"):
            for part in sig.splitlines():
                yield f"{indent}// {part}"
            ready = ", ready=false" if entry.get("handshake") else ""
            yield f"{indent}{kind}_IMPL({entry['args'][0]}{ready}) {{"
            if bodies and entry["args"][0] in bodies:
                yield indent + "    " + bodies[entry["args"][0]]
                yield indent + "}"
                continue
            yield indent + "    // TODO implement behavior and update readiness if applicable."
            if kind == "QUERY":
                yield indent + "    return {};"
            else:
                for typename, name in entry["responses"]:
                    yield f"{indent}    {name} = {typename}{{}};"
            yield indent + "}"
        else:
            # REQUESTs and ASYNC endpoints are already in scope. A second
            # declaration in an implementation would be an interface error.
            for part in (sig + ";").splitlines():
                yield f"{indent}// {part}"


def _ports(entries, guards=()):
    for entry in entries:
        if entry["kind"] == "WHEN":
            yield from _ports(entry["body"], guards + (entry["args"][0],))
        elif "pins" in entry:
            yield entry, guards


def _unique(base, used):
    name = base
    suffix = 1
    while name in used:
        suffix += 1
        name = f"{base}_{suffix}"
    used.add(name)
    return name


def _sv(entries, rule, drivers=None):
    # Coalesce identical physical signatures. Packed widths and lane counts
    # are parameters, but a change of direction or array rank needs a new pin.
    groups = {}
    has_requests = False
    for port, guards in _ports(entries):
        has_requests |= port["kind"] == "REQUEST"
        for pin in port["pins"]:
            key = pin["name"], pin["input"], bool(port.get("dimensions"))
            groups.setdefault(key, []).append((pin, guards))
    if has_requests:
        rule["dependencies"] = {"calls": {"tick": "*"}, "combinational": {}}

    ports = ["input logic clk", "input logic rstn"]
    used = {"clk", "rstn", *(key[0] for key in groups)}
    params = []
    type_widths = {}
    bindings = rule["parameters"] = {}
    shapes = rule["port_shapes"] = {}
    outputs = []

    def parameter(base, expression=None, default=1, kind="int"):
        name = _unique(base, used)
        params.append(f"parameter {kind} {name} = {default}")
        if expression is not None:
            bindings[name] = expression
        return name

    for entry in entries:
        kind = entry["kind"]
        name, *rest = entry["args"]
        if kind in ("PARAMETER", "BOOL_PARAMETER", "DERIVED"):
            parameter("VUL_" + name, name, kind="longint signed")
        elif kind == "TYPE_PARAMETER":
            type_widths[name] = parameter("VUL_BITS_" + name, f"bitwidth({name})")
        elif kind == "OPTION_PARAMETER":
            for choice in rest[1:]:
                parameter(f"VUL_{name}_{choice}", f"{name} == {choice}", 0)

    mapped = set()
    for (logical, incoming, array), variants in groups.items():
        physical = logical if logical not in mapped else _unique("vul_alt_" + logical, used)
        mapped.add(logical)
        shape = {"input": incoming}
        if logical != physical:
            shape["pin"] = logical
        if all(guards for _, guards in variants):
            shape["enabled"] = parameter("HAS_" + physical, default=0)
        types = {pin["type"] for pin, _ in variants}
        typename = next(iter(types)) if len(types) == 1 else None
        packed = ""
        if typename != "bool":
            width = type_widths.get(typename)
            if not width:
                width = shape["width"] = parameter("BITS_" + physical)
            packed = f"[{width}-1:0] "
        dims = ""
        if array:
            shape["array"] = True
            count = shape["count"] = parameter("LANES_" + physical)
            dims = f"[{count}]"
        if len(shape) > 1:
            shapes[physical] = shape
        direction = "input" if incoming else "output"
        ports.append(f"{direction} logic {packed}{physical}{dims}")
        if not incoming:
            zero = "'{default:'0}" if array else "'0"
            outputs.append((drivers or {}).get(physical, f"    assign {physical} = {zero};"))

    if not shapes:
        del rule["port_shapes"]
    if not bindings:
        del rule["parameters"]
    yield "`timescale 1ns/1ps"
    yield "// VUL binds all parameters at instantiation. Defaults only support standalone lint."
    for line in _vul(entries, interface=True):
        for part in line.splitlines():
            yield "// " + part
    header = "module " + rule["module"]
    if params:
        header += " #(\n    " + ",\n    ".join(params) + "\n)"
    yield header + " ("
    yield "    " + ",\n    ".join(ports)
    yield ");"
    if not drivers:
        yield "    // TODO replace idle drivers with behavior, including reset and timing."
    if has_requests:
        yield "    // Update dependencies.calls and .combinational when adding REQUEST drivers."
    yield from outputs
    yield "endmodule"


def behavior(description, bodies=None):
    lines = ["// Public declarations are inherited from the interface.",
             *_vul(description["declarations"], bodies=bodies)]
    return "\n".join(lines) + "\n"


def render(description, name, backends, active=False, *, bodies=None, drivers=None):
    """Render only expected files. No file names are read from mutable state."""
    entries = description["declarations"]
    selected = description.get("specialization")
    manifest = description["manifest"].copy()
    for legacy in ("simulation", "sim", "rtl"):
        manifest.pop(legacy, None)
    implementations = manifest["implementations"] = []
    files = {}
    if description["single"]:
        files["interface.vul"] = "\n".join(_vul(entries, interface=True)) + "\n"
    if "sim" in backends:
        path = f"sim/{name}.vul"
        implementations.append({"id": "sim", "kind": "vul", "backend": ["sim"], "source": path})
        files[path] = behavior(description, bodies)
    if "rtl" in backends:
        path = f"rtl/{name}.sv"
        rule = {"id": "rtl", "kind": "sv", "backend": ["rtl"], "module": "VulStub_" + name,
                "source": path}
        implementations.append(rule)
        files[path] = "\n".join(_sv(entries, rule, drivers)) + "\n"
    if selected is not None:
        conditions = [f"{name} == {json.dumps(value)}" for name, value in selected["parameters"].items()]
        conditions += [f"{name} == {value}" for name, value in selected["options"].items()]
        conditions += [f"{name}.name == '{value['name']}'" for name, value in selected["types"].items()]
        for impl in implementations:
            impl["when"] = " && ".join(conditions) or "true"
    path = "manifest.json" if active else "manifest.stub.json"
    files[path] = json.dumps(manifest, indent=2, ensure_ascii=False, sort_keys=True) + "\n"
    return files


def state_text(module, backends, bases, active=False, shared=False):
    state = stub_payload("stub-write", {"module": module, "active": active, "shared": shared,
                                        "backends": sorted(backends), "bases": bases})
    return json.dumps(state, sort_keys=True, ensure_ascii=False, indent=2) + "\n"


def _read(path, Failure, *, raw=False):
    if path.is_symlink() or path.parent.is_symlink():
        raise Failure("E_CONFLICT", f"refusing to follow a stub output symlink: {path}")
    if not path.exists():
        return None
    if not path.is_file():
        raise Failure("E_CONFLICT", f"expected a regular file: {path}")
    data = path.read_bytes()
    return data if raw else data.decode("utf-8")


def _save(path, original, text, Failure):
    path.parent.mkdir(parents=True, exist_ok=True)
    if _read(path, Failure) != original:
        raise Failure("E_CONFLICT", f"{path} changed during generation")
    if original is None:
        with path.open("x", encoding="utf-8") as f:
            f.write(text)
        return
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as tmp:
        try:
            tmp.write(text.encode("utf-8"))
            tmp.close()
            os.chmod(tmp.name, path.stat().st_mode & 0o777)
            os.replace(tmp.name, path)
        finally:
            Path(tmp.name).unlink(missing_ok=True)


def _edits(base, variant):
    matcher = difflib.SequenceMatcher(None, base, variant.splitlines(True), autojunk=False)
    for tag, start, end, a, b in matcher.get_opcodes():
        if tag != "equal":
            yield start, end, matcher.b[a:b]


def _merge(base, current, desired):
    """Merge disjoint edits. Never reassign a hand-written body across a conflict."""
    if current is None or current == base or current == desired:
        return desired
    if base is None:
        return None
    if base == desired:
        return current
    lines = base.splitlines(True)
    edits = sorted([*_edits(lines, current), *_edits(lines, desired)])
    merged = []
    cursor = 0
    prev = None
    for edit in edits:
        if prev == edit:
            continue
        start, end, replacement = edit
        if start < cursor or (prev and start == end == prev[0] == prev[1]):
            return None
        merged.extend(lines[cursor:start])
        merged.extend(replacement)
        cursor = end
        prev = edit
    return "".join(merged + lines[cursor:])


def _import_roots(path):
    # Discovery enumerates the physical directory but the native index
    # normalizes ".." before resolving symlinks for each -c or -C candidate.
    return {Path(path).resolve(), Path(os.path.abspath(path)).resolve()}


def overlaps_stub(args, names, report):
    # Never depend on parsing a manifest or baseline to protect its tree.
    roots = list(names)
    for component in args.component:
        roots.extend(_import_roots(component))
    if args.cache:
        roots.append(args.cache)
    if args.out:
        roots.append(args.out)
    else:
        roots.extend(name + "-stubs" for name in names)
    if any(report.is_relative_to(Path(root).resolve()) for root in roots):
        return True
    if any((parent / STATE).exists() for parent in report.parents):
        return True
    # -C searches recursively. Leave independent report directories in a
    # library usable, even if the selected package cannot be loaded.
    for library in args.component_lib:
        # Single-file discovery is enabled by the directory being enumerated.
        single = (Path(library) / "vul-library.json").is_file()
        for root in _import_roots(library):
            if not report.is_relative_to(root):
                continue
            if any((parent / "manifest.json").exists()
                   for parent in report.parents if parent.is_relative_to(root)):
                return True
            if (report.name == "vul-library.json" or report.suffix == ".vulcomp" or
                    report.suffix == ".vul" and single):
                return True
    return False


def stub(args, core, Failure):
    if args.backend and args.backend not in ("sim", "rtl"):
        raise Failure("E_PROVIDER", "--backend expects sim or rtl")
    description = core(args, "stub-declarations")
    selected = description.get("specialization")
    dest = args.out or Path(args.name + "-stubs")
    if args.out is None and (args.check or args.diff or args.update):
        source = Path(description["source"])
        if (source / STATE).is_file():
            if (dest / STATE).is_file() and source.resolve() != dest.resolve():
                raise Failure("E_ARG", f"multiple managed directories, choose -o {source} or -o {dest}")
            dest = source
    snapshot = _read(dest / STATE, Failure, raw=True)
    state = {}
    if snapshot is not None:
        state = stub_payload("stub-read", snapshot)
        snapshot = snapshot.decode("utf-8")
        if state["module"] != args.name:
            raise Failure("E_CONFLICT", f"{dest / STATE} /module belongs to another module")
    active = state.get("active", False)
    shared = state.get("shared", False)
    backends = set(state.get("backends", []))
    extending = bool(args.backend and backends and args.backend not in backends)
    if args.backend:
        backends.add(args.backend)
    elif not backends or not (args.check or args.diff or args.update):
        backends.update(("sim", "rtl"))
    # A shared VUL body has no generated pin mappings. Its manifest belongs
    # to the author and must never be replaced with dual backend providers.
    files = ({"behavior.vul": behavior(description)} if shared else
             render(description, args.name, backends, active))
    manifest = "manifest.json" if active else "manifest.stub.json"
    result = {"written": [], "preserved": [], "changes": [], "conflicts": [],
              "manifest": str(dest / manifest), "backends": sorted(backends),
              "generic": selected is None, "semantic_key": description["semantic_key"]}
    if selected is not None:
        result["specialization"] = selected
    bases = state.get("bases", {}).copy()
    plan = []
    patch = []
    for file, desired in files.items():
        path = dest / file
        current = _read(path, Failure)
        base = bases.get(file)
        merged = _merge(base, current, desired)
        if merged is None:
            result["conflicts"].append(str(path))
        if merged != current or desired != base:
            result["changes"].append(str(path))
            if args.diff:
                # For conflicts show the proposed generator change separately
                # from the user's edits. Nothing from the patch is auto-applied.
                before, after = (base or current, desired) if merged is None else (current, merged)
                patch.extend(difflib.unified_diff((before or "").splitlines(True), after.splitlines(True),
                                                  "a/" + file, "b/" + file))
        # A second explicit backend may extend our own pristine candidate,
        # but never an active manifest or an edited candidate without --update.
        expand = extending and file == "manifest.stub.json" and current == base
        if merged is None or (current is not None and current != merged and not args.update and not expand):
            result["preserved"].append(str(path))
            continue
        bases[file] = desired
        if current == merged:
            result["preserved"].append(str(path))
        else:
            plan.append((path, current, merged))

    stale = bool(result["changes"])
    result["status"] = "CONFLICT" if result["conflicts"] else "STALE" if stale else "OK"
    if args.diff:
        result["diff"] = "".join(patch)
        return result
    if args.check:
        if stale:
            raise Failure("E_STALE", "stub changes in " + ", ".join(result["changes"]) +
                          ". Run stub --diff to review.")
        return result
    if args.update and result["conflicts"]:
        raise Failure("E_CONFLICT", "overlapping or unmanaged files: " + ", ".join(result["conflicts"]) +
                      ". No files updated. Run stub --diff and resolve manually.")
    # Validate and serialize the complete next baseline before changing any file.
    updated = state_text(args.name, backends, bases, active, shared)
    for path, current, contents in plan:
        _save(path, current, contents, Failure)
        result["written"].append(str(path))
    if updated != snapshot:
        _save(dest / STATE, snapshot, updated, Failure)
    if not result["conflicts"] and all(bases.get(file) == text for file, text in files.items()):
        result["status"] = "OK"
    return result
