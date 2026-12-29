"""Inspect selected hardware facts independently of the backend's importer."""
from base64 import b64decode
import errno
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from tools.cxx import compiler_env
from tools.design_routes import artifacts, check_match


def files(root, route, driver=True):
    if driver:
        # No source spans are required in a static package. Keep signal names,
        # RTL line numbers, compiled content, build lists and executable bits.
        result = artifacts(root, route, cross_input=True)
        return {k: v for k, v in result.items() if not k.startswith("component-debug/")}
    result = {}
    for file in root.rglob("*"):
        if not file.is_file() or "component-debug" in file.parts:
            continue
        data = file.read_bytes()
        if file.suffix == ".dbgmap":
            data = data.split(b"\n", 1)[0]
        elif file.suffix == ".signals":
            data = re.sub(rb"^(\S+ \d+) (source|use|pipeline)\b.*$", rb"\1", data, flags=re.M)
        result[file.relative_to(root).as_posix()] = (os.access(file, os.X_OK), hashlib.sha256(data).hexdigest())
    return result


def compare(expected, actual, route, driver=True):
    check_match(files(actual, route, driver), files(expected, route, driver))


def manifest(path):
    return json.loads((path / "static.json").read_bytes())


def ref(table, key):
    return table[int(key[1:])]


def counter(doc, out):
    assert len(doc["instances"]) == len(doc["definitions"]) == 1
    definition, = doc["definitions"]
    assert definition["module"] == "Counter"
    assert definition["bindings"] == [{"name": "WIDTH", "role": "parameter",
                                      "value": {"kind": "int", "value": "13"}}]
    port, = definition["ports"]
    assert port["name"] == "readValue" and ref(doc["types"], port["result"])["bits"] == 13
    assert "[12:0] readValue__query__" in (out / "top.sv").read_text()
    raw = json.dumps(doc)
    assert "Missing" not in raw and "unused" not in raw and "driver" not in doc
    assert all(f["role"] in ("runtime", "timing") for f in doc["files"])


def variants(doc):
    instances = doc["instances"]
    assert len(instances) == 6
    lanes = instances[0]["children"]
    assert [row["coord"] for row in lanes] == [[0], [1], [2]]
    for i, row in enumerate(lanes):
        lane = ref(instances, row["instance"])
        definition = ref(doc["definitions"], lane["definition"])
        assert definition["module"] == "StepCounter"
        params = {b["name"]: b["value"]["value"] for b in definition["bindings"]}
        assert (params["STEP"], params["DELTA"]) == (str(i), str(i * 2))
        assert len(lane["children"]) == int(i > 0)
        if i:
            child = ref(instances, lane["children"][0]["instance"])
            assert ref(doc["definitions"], child["definition"])["module"] == "Accumulator"


def stream(doc, cdc):
    clocks = doc["clocks"]
    if cdc:
        assert len(clocks) == 5 and sum(c["kind"] == "source" for c in clocks) == 3

    def source(key):
        while "parent" in (row := ref(clocks, key)):
            key = row["parent"]
        return key

    queue, = [q for node in doc["instances"] for q in node["queueClocks"] if q["queue"] == "stream"]
    writer, reader = queue["writer"], queue["reader"]
    assert writer != reader and queue["cdc"] == cdc == (source(writer) != source(reader))


def check(case, doc, route):
    assert doc["target"]["route"] == route and "driver" in doc
    instances, definitions = doc["instances"], doc["definitions"]
    top = instances[0]
    if case == "example/array1d/Main.utb":
        assert len(instances) == 5 and len(definitions) == 2 and len(top["connections"]) == 4
        assert [(c["slot"], c["coord"], c["instance"]) for c in top["children"]] == [
            ("lane", [i], f"I{i+1}") for i in range(4)]
        assert all(i["definition"] == "D1" for i in instances[1:])
        objects = definitions[1]["implementation"]["logic"]["objects"]
        assert [(o["kind"], o["name"]) for o in objects] == [("register", "datareg")]
        alias, = top["aliases"]
        assert alias["name"] == "lane0_in" and alias["targets"] == [
            {"instance": "I1", "port": "left_in", "coord": []}]
    elif case == "example/mixed_arg_resp_order/Main.utb":
        mixed, = [p for p in definitions[0]["ports"] if p["name"] == "mixed"]
        assert [(f["role"], f["name"]) for f in mixed["fields"]] == [
            ("arg", "lhs"), ("resp", "result"), ("arg", "rhs")]
    elif case == "regression/array/Main.utb":
        rows, cols = definitions[0]["childSlots"][0]["dims"]
        assert [c["coord"] for c in top["children"]] == [[i, j] for i in range(rows) for j in range(cols)]
        assert any(edge["from"]["instance"] == "I0" and edge["from"]["port"] == "left"
                   for edge in top["connections"])
    elif case == "example/component_variants/Main.utb" and route == "sim":
        variants(doc)
    elif case == "example/component_v1/typed_fifo/Main.utb":
        unit, = doc["inputs"]["units"]
        expected = "sim/FIFO.hpp" if route == "sim" else "rtl/FIFO.sv"
        assert [ref(doc["files"], f)["path"] for f in unit["sources"] + unit["support"]] == [
            "components/FIFO/" + expected]
        assert top["connections"][0]["from"]["port"] == "offer"
    elif case == "example/prodcon/Main.utb":
        assert len(instances) == 3 and len(top["connections"]) == 2
        consumer, = [d for d in definitions if d["module"] == "Consumer"]
        recv, = consumer["implementation"]["logic"]["services"]
        ready = recv["ready"]["code"]
        assert recv["port"] == "recv" and b64decode(ready["text"]) == b"return (((cycle & 1) == 0));\n"
        assert doc["driver"]["callbacks"] == [{"port": "output", "phase": "execute", "coord": []}]
    elif case == "example/staged_pipeline/Main.utb" and route == "sim":
        plan = doc["execution"]
        domain, = plan["domains"]
        assert domain["mode"] == "flat"
        actions = []
        for action in domain["actions"]:
            assert action["kind"] == "tick"
            node = ref(instances, action["instance"])
            definition = ref(definitions, node["definition"])
            tick = definition["implementation"]["logic"]["ticks"][action["index"]]
            actions.append((definition["module"], tick.get("stage", {}).get("name", "tick" + str(action["index"]))))
        assert actions == [("Top", "writeback"), ("Top", "compute"), ("Producer", "tick0"), ("Top", "__vul_sp_input")]
        assert {row["instance"]: len(row["order"]) for row in plan["logicOrder"]} == {"I0": 4, "I1": 1}
    elif case == "example/pipeline_requests/Main.utb":
        checkout, = definitions[0]["implementation"]["logic"]["pipelines"]
        assert checkout["name"] == "checkout" and checkout["latency"] == 5
        assert checkout["requestStages"] == {"price": 2, "post": 4}
    elif case in ("example/cdc/Main.utb", "example/asyncqueue/Main.utb"):
        stream(doc, case == "example/cdc/Main.utb")


def start_tool(run, *args, **kwargs):
    # After a cross-device copy, a concurrent fork can briefly hold the
    # executable's write descriptor. Only retry exec failures, never exits.
    for delay in (0.01, 0.02, 0.04, 0.08):
        try:
            return run(*args, **kwargs)
        except OSError as error:
            if error.errno != errno.ETXTBSY:
                raise
            time.sleep(delay)
    return run(*args, **kwargs)


def isolated(tool, cwd, *args, reject=False):
    """An empty cwd with a separate HOME, TMPDIR and a tool without adjacent data."""
    with tempfile.TemporaryDirectory(dir=cwd) as name:
        area = Path(name)
        for folder in ("empty", "home", "tmp"):
            (area / folder).mkdir()
        exe = area / tool.name
        try:
            os.link(tool, exe)
        except OSError:
            shutil.copy(tool, exe)
        env = compiler_env(HOME=str(area / "home"), TMPDIR=str(area / "tmp"))
        proc = start_tool(subprocess.run, [exe, *args], cwd=area / "empty", env=env, text=True, capture_output=True)
        if proc.returncode != (1 if reject else 0):
            raise RuntimeError(f"{tool.name} exited {proc.returncode}: {(proc.stdout + proc.stderr)[-2500:]}")
        for folder in ("empty", "tmp"):
            extra = list((area / folder).iterdir())
            if extra:
                raise ValueError(f"{tool.name} left temporary files {extra}")
        if tool.name == "vulstatic_consumer" and "guards=22 forbidden_calls=0\n" not in proc.stdout:
            raise ValueError(f"missing call counts: {proc.stdout}")
        return proc.stderr if reject else proc.stdout


def libraries_for(profile, program):
    common = {"vul_common", "vulir_document"}
    if profile == "FRONTEND":
        return common | {"vulcpp_to_vulir"}
    if profile == "MODEL":
        return common | {"vulir_model"}
    if profile in ("CORE", "STATICIZER"):
        core = common | {"vulir_model", "vulcore", "vul_emission_model", "vulstatic_format"}
        if profile == "CORE":
            return core
        libs = core | {"vulstatic_reader", "vul_staticizer"}
        return libs | {"vul_draft_host"} if program == "vulir2static" else libs
    libs = common | {"vulstatic_format", "vulstatic_reader"}
    if profile != "READER":
        libs.update({"vul_emission_model", "vulgen_headers", "vulstatic_assembly"})
    if profile in ("FULL", "STATIC_SIM"):
        libs.add("vulstatic_sim")
    if profile in ("FULL", "STATIC_RTL"):
        libs.add("vulstatic_rtl")
    if profile == "FULL":
        libs.add("vulstatic")
    return libs


def check_targets(binary, profile, libraries):
    targets = set((binary / "targets.txt").read_text().splitlines())
    actual = {t for t in targets if t.startswith(("vul", "predicate-expand"))}
    extras = {
        "FRONTEND": {"vulcpp2ir"},
        "MODEL": {"vulstatic_format"},
        "CORE": {"vul_staticizer_records"},
        "STATICIZER": {"vul_staticizer_records", "vulir2static", "vul_draft_host"},
        "STATIC_RTL": {"predicate-expand-objects"},
    }
    expected = libraries | extras.get(profile, set())
    assert actual == expected, (profile, actual ^ expected)


def linkage(binary, client, profile, evidence=None):
    """Verify real link inputs as well as symbols left in the executable."""
    from call_guards import GUARDS

    tool = binary / client
    if (binary / "build.ninja").exists():
        command = subprocess.check_output(["ninja", "-C", binary, "-t", "commands", client],
                                          text=True).splitlines()[-1]
    else:
        link = binary / f"CMakeFiles/{tool.name}.dir/link.txt"
        if not link.exists():
            link, = binary.rglob(f"CMakeFiles/{tool.name}.dir/link.txt")
        command = link.read_text()
    libraries = libraries_for(profile, tool.name)
    raw = subprocess.check_output(["nm", "-C", tool], text=True)
    deps = subprocess.check_output(["ldd", tool], text=True)
    if evidence is not None:
        (evidence / f"{tool.name}.link.txt").write_text(command)
        (evidence / f"{tool.name}.ldd.txt").write_text(deps)
        # Save all strong text symbols and call guards. Check the complete nm
        # output below, including weak definitions and unresolved references.
        (evidence / f"{tool.name}.nm.txt").write_text("".join(
            line for line in raw.splitlines(True) if " T " in line or "__wrap_" in line))
    actual = set(re.findall(r"(?:lib|-l)(vul\w+)(?:\.a|\.so|\s|$)", command))
    assert actual == libraries, (actual ^ libraries, command)
    if profile != "FULL":
        check_targets(binary, profile, libraries)
    if profile in ("FRONTEND", "MODEL", "READER"):
        assert not re.search(r"lib(?:LLVM|clang)", command + deps), deps
        cache = (binary / "CMakeCache.txt").read_text()
        assert all(key not in cache for key in ("LLVM_DIR:", "Clang_DIR:", "LIBCLANG_LIBRARY:"))
        if profile != "READER":
            assert "OPENSSL_CRYPTO_LIBRARY:" not in cache and "libcrypto" not in command + deps
    if profile == "FRONTEND":
        libs = {Path(arg).name for arg in command.split() if arg.endswith(".a") or arg.startswith("-l")}
        assert libs == {f"lib{name}.a" for name in libraries}, libs
    symbols = "\n".join(line for line in raw.splitlines() if "__wrap_" not in line)
    if profile != "FRONTEND":
        assert "vulcpp::" not in symbols
    if profile not in ("FULL", "STATIC_RTL"):
        assert "predicate-expand" not in command and "generateLogicRTLWithRTLzz(" not in symbols
    if profile in ("FRONTEND", "MODEL", "CORE", "STATICIZER"):
        for name in ("vulir::statics::assemble", "vulir::statics::assembleTree", "vulir::statics::replay",
                     "vulir::statics::deliver", "vulir::statics::generateSim", "vulir::statics::generateRtl",
                     "vulir::Project::simgen", "vulir::Project::rtlgen", "vulir::freezeStatic"):
            assert name + "(" not in symbols, name
        assert ("vulir::captureStatic(" in symbols) == (profile == "STATICIZER")
        if profile == "CORE":
            assert "vulir::Project::assess(" in symbols
    else:
        for name in (*GUARDS, "vulir::checkSyntax", "vulir::validateSourceUnit", "vulcpp::readProject", "vulir::freezeStatic", "vulir::captureSnapshot",
                     "vulir::captureStatic", "vulir::resolveObservation", "vulir::statics::captureRecords",
                     "vulir::detail::prepare"):
            assert name + "(" not in symbols, name
    for library, entry in (("vulstatic", "emitStatic"),
                           ("vulstatic_sim", "emitSim"), ("vulstatic_rtl", "emitRtl"),
                           ("vulstatic_sim", "emitStaticSim"), ("vulstatic_rtl", "emitStaticRtl")):
        assert (f"vulir::{entry}(" in symbols) == (library in libraries), entry
    if tool.name != "vulir2static":
        assert ("vulir::loadStatic(" in symbols) == ("vulstatic_reader" in libraries)
    if profile in ("READER", "STATICIZER"):
        assert "vulir::saveStatic(" in symbols
    if profile == "FULL":
        for mode in ("sim", "rtl", "both"):
            program = binary / f"vulassess_{mode}"
            output = subprocess.check_output([program], cwd=Path(__file__).resolve().parents[2], text=True)
            if evidence is not None:
                (evidence / f"{program.name}.log").write_text(output)
            print(f"A03 {mode} static adapter PASS", flush=True)
        assert "static_guards.rsp" in command, command
        guards = (binary / "static_guards.rsp").read_text().splitlines()
        assert len(set(guards)) == len(guards) == 22
        assert all(" __wrap_" + flag.removeprefix("--wrap=") in raw for flag in guards)
    print(f"S09 {profile} link and symbols PASS: {', '.join(sorted(libraries))}", flush=True)
