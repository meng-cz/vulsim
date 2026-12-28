"""VulCPP -> on-disk VULIR -> independent document reader and backend host."""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BIN = ROOT / "build"
CLI = BIN / "vulcpp2ir"
READER = BIN / "vulir_document_reader"
PRODCON = ROOT / "example/prodcon"
CIRCT = os.environ.get("VUL_REGRESSION_CIRCT") != "0"


def run(*args, cwd=ROOT, data=None, env=None, reject=False):
    process = subprocess.run(args, cwd=cwd, input=data, env=env, capture_output=True)
    if (process.returncode <= 0 if reject else process.returncode != 0):
        tail = (process.stdout + process.stderr)[-4000:].decode(errors="replace")
        raise AssertionError(f"{args} returned {process.returncode}\n{tail}")
    if reject:
        assert process.stderr, f"{args} missing diagnostic"
        return process.stderr.decode()
    return process.stdout


def read(path, *reference):
    encoded = run(READER, path)
    assert encoded == path.read_bytes().strip(), f"noncanonical re-encoding: {path}"
    if reference:
        # Member equality covers the entire tree independently of the JSON field table.
        run(BIN / "vulcpp_reference", *reference, data=encoded)
    return json.loads(encoded)["document"]


def link_command(target):
    if (BIN / "build.ninja").is_file():
        return run("ninja", "-C", BIN, "-t", "commands", target).decode().splitlines()[-1]
    return (BIN / f"CMakeFiles/{target}.dir/link.txt").read_text()


def frontend(work):
    # Whitelist just the sources and headers distributed to a standalone frontend.
    src = work / "src"
    src.mkdir()
    shutil.copy(ROOT / "CMakeLists.txt", src)
    (src / "tools").mkdir()
    shutil.copy(ROOT / "tools/vulcpp2ir.cpp", src / "tools")
    shutil.copytree(ROOT / "third_party/json", src / "third_party/json")
    shutil.copytree(ROOT / "src/cppparse", src / "src/cppparse")
    shutil.copytree(ROOT / "src/vulcpp", src / "src/vulcpp",
                    ignore=shutil.ignore_patterns("project_parser.*", "reload.cpp"))
    for name in ("errormsg.cpp", "errormsg.hpp", "type.cpp", "type.h", "cppparse.hpp",
                 "vullib.hpp", "toposort.hpp", "stringop.hpp"):
        shutil.copy(ROOT / "src" / name, src / "src")
    (src / "src/vulir").mkdir()
    for file in (ROOT / "src/vulir").iterdir():
        if file.stem in {"arguments", "diagnostic", "document_json", "document_schema", "draft",
                         "input", "kinds", "location_error", "model", "navigation", "source_ref", "validate"}:
            shutil.copy(file, src / "src/vulir")
    build = work / "frontend"
    run("cmake", "-G", "Unix Makefiles", "-S", src, "-B", build,
        "-DVUL_BUILD_PROFILE=FRONTEND", "-DCMAKE_CXX_FLAGS=-O0")
    run("cmake", "--build", build, "--target", "vulcpp2ir", "--parallel", "1")
    cache = (build / "CMakeCache.txt").read_text()
    assert all(key not in cache for key in ("LLVM_DIR:", "LIBCLANG_LIBRARY:", "OPENSSL_CRYPTO_LIBRARY:",
                                            "CURSES_LIBRARY:", "LIBXML2_LIBRARY:"))
    link, = build.rglob("vulcpp2ir.dir/link.txt")
    libs = [Path(arg).name for arg in link.read_text().split() if arg.endswith(".a") or arg.startswith("-l")]
    assert set(libs) == {"libvulcpp_to_vulir.a", "libvulir_document.a", "libvul_common.a"}, libs
    reader = link_command("vulir_document_reader")
    assert {Path(arg).name for arg in reader.split() if arg.endswith(".a")} == {
        "libvulir_document.a", "libvul_common.a"}, reader
    host = link_command("vulir_import")
    assert not any(dep in host for dep in ("vulcpp_to_vulir", "vulcpp_frontend", "vuldriver")), host
    for args, count in [(("-m", PRODCON / "Main.utb"), 5), (("--unit", PRODCON / "Consumer.vul"), 1)]:
        path = work / "check.vulir.json"
        run(build / "vulcpp2ir", *args, "-o", path)
        assert len(read(path)["units"]) == count
        installed = work / "installed.vulir.json"
        run(BIN / "install/vulcpp2ir", *args, "-o", installed)
        assert installed.read_bytes() == path.read_bytes()
    print("A01 PASS FRONTEND", *libs, "FULL install/vulcpp2ir prodcon + Consumer", flush=True)


def nodes(items):
    for item in items:
        yield item
        for key in ("decls", "endpoints", "states"):
            yield from nodes(item[key])


def round_trip(path, source, project=False, top=None):
    mode = "-m" if project else "--unit"
    run(CLI, mode, source, *(["-t", top] if top else []), "-o", path)
    return read(path, mode, source, *([top] if top else []))


def bindings(source):
    # Fixture paths are quoted literals. TOP and PROJECT may share a line.
    return {key: (source.parent / path).resolve() for key, path in re.findall(
        r'(?:^|;)\s*(TOP|PROJECT)\s*\(\s*(?:path\s*=\s*)?"([^"]+)"\s*\)',
        source.read_text(), re.MULTILINE)}


def coverage(work, project):
    if project:
        sources = sorted(path for tree in ("example", "regression")
                         for path in (ROOT / tree).rglob("*.utb"))
    else:
        sources = sorted(path for tree in ("example", "example-component", "regression")
                         for path in (ROOT / tree).rglob("*")
                         if path.is_file() and path.suffix in {".uh", ".vul", ".utb"})
    kinds = set()
    extra = explicit = 0
    case = "A03" if project else "A02"
    for i, source in enumerate(sources):
        try:
            doc = round_trip(work / f"{case}-{i}.vulir.json", source, project)
            units = doc["units"]
            for unit in units:
                kinds.update(n["kind"] for n in nodes(unit["decls"]))
            if project:
                main = bindings(source)
                top = main["TOP"]
                if "PROJECT" not in main:
                    assert round_trip(work / f"{case}-{i}-explicit.vulir.json", source, True, top) == doc
                    explicit += 1
                directory = main.get("PROJECT") or bindings(top).get("PROJECT") or top.parent
                modules = [u["name"] for u in units if u["kind"] == "module"]
                entry = doc["entry"]["top"]
                assert entry == top.stem
                local = sorted(p.stem for p in directory.rglob("*.vul") if p != top)
                assert modules == [entry, *local], (modules, local)
                extra += bool(local)
                if source.parent == ROOT / "regression/smoke":
                    rom, = [n for u in units for n in nodes(u["decls"]) if n["kind"] == "rom"]
                    slot = rom["attrs"]["init"]
                    assert {"kind": "asset", "slot": slot} in doc["imports"] and "data.hex" not in str(doc)
            else:
                unit, = units
                role = "component_interface" if source.name == "interface.vul" else {
                    ".uh": "header", ".vul": "module", ".utb": "harness"}[source.suffix]
                assert unit["kind"] == role and unit["id"] in doc["origins"]
        except Exception as error:
            raise AssertionError(f"{case} {source.relative_to(ROOT)}: {error}") from error
    assert len(sources) >= (83 if project else 311) and len(kinds) >= (46 if project else 57)
    if project:
        assert extra >= 16 and explicit >= 5
    else:
        schema = json.loads((ROOT / "doc/vulir/vulir.schema.json").read_text())
        declared = schema["$defs"]["Node"]["properties"]["kind"]["enum"]
        assert len(declared) == len(kinds) and set(declared) == kinds, set(declared) ^ kinds
    print(case, "PASS", len(sources), "projects" if project else "units", len(kinds), "kinds",
          f"{explicit} explicit tops, {extra} with extra modules, smoke ROM slot" if project else "", flush=True)


def optional_fields(work):
    source = work / "Optional.vul"
    source.write_text("""/*计🙂*/REQUEST(implicit);
REQUEST(explicitFalse, handshake=false, dims=[]);
WHEN(false) {
    SERVICE(empty) {}
    CHILD_INSTANCE(Missing, unused);
}
""", encoding="utf-8")
    path = work / "optional.vulir.json"
    doc = round_trip(path, source)
    implicit, explicit, branch = doc["units"][0]["decls"]
    assert not {"handshake", "dims", "body"}.intersection(implicit)
    assert explicit["handshake"] is False and explicit["dims"] == []
    assert branch["attrs"]["expr"] == "false" and branch["decls"][0]["body"]["text"] == ""
    assert branch["decls"][1]["attrs"]["module"] == "Missing"
    assert doc["origins"][implicit["id"]][0]["start"] == {"line": 0, "column": 7}
    renamed = work / "Port.vul"
    shutil.copy(ROOT / "example-component/FIFO/interface.vul", renamed)
    run(CLI, "--unit", renamed, "--role", "interface", "-o", path)
    assert read(path)["units"][0]["kind"] == "component_interface"
    print("A02 PASS presence, UTF-16, inactive WHEN, explicit interface", flush=True)


def formats(work):
    sample = ROOT / "doc/vulir/example.vulir.json"
    read(sample)
    path = work / "draft.json"
    # A pre-converter v1 editor draft may refer to a top that is not yet present.
    old = b'{"document":{"dialect":"vulcpp-0.1","entry":{"top":"Pending"},"format":"VULIR","imports":[],"origins":{},"units":[],"version":"0.1"},"format":"VULIR-Draft","version":1}'
    path.write_bytes(old)
    assert run(READER, path, "--draft") == old
    assert "IR_SCHEMA" in run(READER, path, reject=True)
    for bad, pointer in [
        (old.replace(b'"version":1', b'"version":2'), "/version"),
        (old.replace(b'"0.1"', b'"0.2"'), "/version"),
        (old.replace(b'"units":[]', b'"units":[],"units":[]'), "/document/units"),
        (old.replace(b'"units":[]', b'"units":{}'), "/document/units"),
        (old[:-1], "IR_JSON"), (old + b"\0", "IR_JSON"),
    ]:
        path.write_bytes(bad)
        assert pointer in run(READER, path, "--draft", reject=True), bad


def conflicts(work):
    root = work / "conflict"
    shutil.copytree(PRODCON, root)
    main = root / "Main.utb"
    sub = root / "sub"
    sub.mkdir()
    (sub / "Producer.vul").hardlink_to(root / "Producer.vul")
    # The alias sorts first, but the module name and source URI must use the real file.
    (sub / "Alias.vul").symlink_to("../Consumer.vul")
    path = work / "conflict.vulir.json"
    run(CLI, "-m", main, "-o", path)
    doc = read(path)
    assert len(doc["units"]) == 5
    consumer, = [u for u in doc["units"] if u["name"] == "Consumer"]
    assert Path(doc["origins"][consumer["id"]][0]["uri"]) == root / "Consumer.vul"
    # Protect a direct input as well as a different filename for a discovered source.
    alias = work / "protected.vulir.json"
    alias.hardlink_to(root / "Consumer.vul")
    for args, target in [(("--unit", main), main), (("-m", main), alias)]:
        before = target.read_bytes()
        assert "overwrite input" in run(CLI, *args, "-o", target, reject=True)
        assert target.read_bytes() == before
    assert alias.samefile(root / "Consumer.vul")
    saved = path.read_bytes()
    run(CLI, "-m", main, "-o", path)
    assert path.read_bytes() == saved
    # A separate physical file with the same name must conflict even with the top.
    shutil.copy(root / "TopModule.vul", sub)
    assert "TopModule.vul" in run(CLI, "-m", main, "-o", path, reject=True)
    assert path.read_bytes() == saved
    (sub / "TopModule.vul").rename(sub / "Unused.vul")
    shutil.copy(sub / "Unused.vul", root)
    assert "Unused.vul" in run(CLI, "-m", main, "-o", path, reject=True)
    assert path.read_bytes() == saved
    broken = sub / "Broken.vul"
    broken.write_text("REGISTER(missingType);\n")
    assert str(broken) in run(CLI, "--unit", broken, "-o", path, reject=True)
    assert "--unit" in run(CLI, "--unit", broken, "-m", main, "-o", path, reject=True)
    assert path.read_bytes() == saved
    # The original lazy path still ignores unused duplicates and malformed modules.
    (sub / "Producer.vul").unlink()
    run(BIN / "vulsimgen", "-m", main, "-o", work / "lazy")
    (sub / "Unused.vul").unlink()
    assert "Broken.vul" in run(CLI, "-m", main, "-o", path, reject=True)
    assert path.read_bytes() == saved
    # Fail the final rename after writing a temporary file in the target directory.
    publish = work / "publish"
    destination = publish / "occupied"
    destination.mkdir(parents=True)
    (destination / "keep").write_bytes(saved)
    assert str(destination) in run(CLI, "--unit", root / "Producer.vul", "-o", destination, reject=True)
    assert list(publish.iterdir()) == [destination] and (destination / "keep").read_bytes() == saved


def dependencies(work):
    root = work / "headers"
    header = root / "header"
    header.mkdir(parents=True)
    (header / "z.uh").write_text("CONFIG(BASE, 7);\n")
    (header / "link.uh").hardlink_to(header / "z.uh")
    (header / "alias.uh").symlink_to("z.uh")
    (header / "a.uh").write_text('#include "z.uh"\n#include "link.uh"\n#include "alias.uh"\n'
                                 '#include "z.uh"\nCONFIG(BITS, BASE+1);\n')
    (root / "Top.vul").write_text("REGISTER(count, Int<BITS>);\n")
    main = root / "Main.utb"
    main.write_text('TOP("Top.vul");\nSIMULATION() {}\n')
    path = work / "headers.vulir.json"
    doc = round_trip(path, main, True)
    base, dependent, top, harness = doc["units"]
    assert dependent["dependencies"] == [base["id"]] and base["decls"][0]["attrs"]["name"] == "BASE"
    assert top["name"] == "Top" and harness["kind"] == "harness"
    run(CLI, "-t", root / "Top.vul", "-p", root, "-o", path)
    assert read(path)["entry"] == {"top": "Top"}


def no_generator(work):
    pkg = work / "GeneratedCounter"
    shutil.copytree(ROOT / "example-component/GeneratedCounter", pkg)
    marker = work / "called"
    (pkg / "generate.py").write_text(
        f"#!/usr/bin/env python3\nfrom pathlib import Path\nPath({str(marker)!r}).touch()\nraise SystemExit(1)\n")
    path = work / "component.vulir.json"
    run(CLI, "-p", pkg, "-m", pkg / "tests/Main.utb", "-o", path)
    refs = [n["attrs"]["module"] for u in read(path)["units"] for n in nodes(u["decls"]) if n["kind"] == "instance"]
    assert refs == ["GeneratedCounter", "GeneratedCounter"] and not marker.exists()


def prodcon(work):
    design = work / "design"
    shutil.copytree(PRODCON, design)
    # Reuse the original readProject producer only for the live baseline.
    # The import process receives just the CLI document, never a snapshot.
    live = work / "live"
    path = work / "prodcon.vulir.json"
    run(CLI, "-m", design / "Main.utb", "-o", path)
    # The snapshot test adds an unrelated file after capturing the live design.
    run(BIN / "vulir_producer", work, live, "prodcon", "sim")
    design.rename(work / "moved")
    units = read(path)["units"]
    assert len(units) == 5
    modules = {u["name"]: u for u in units if u["kind"] == "module"}
    assert set(modules) == {"TopModule", "Producer", "Consumer"}
    assert sum(n["kind"] == "connect" for n in nodes(modules["TopModule"]["decls"])) == 2
    versions = [n["attrs"]["name"] for n in modules["Consumer"]["decls"] if n["kind"] == "version"]
    assert versions == ["even_ready", "always_ready"]
    print("A03 PASS prodcon without sources: 5 units, 2 connections, both VERSION branches", flush=True)
    imported = work / "imported"
    imported.mkdir()
    run(BIN / "vulir_import", path, imported, str(int(CIRCT)))
    before = json.loads((live / "reference.json").read_text())
    after = json.loads((imported / "imported.json").read_text())
    assert after == before, "prodcon analysis differs after import"
    instances = after["instances"]
    assert len(instances) == 3 and len(instances[0]["connections"]) == 2
    assert all(row["update_seq"] and row["spec"]["requests"] for row in instances)
    assert any("recv" in row.get("ready", {}) for row in instances)
    print("A05 PASS prodcon instances, ports, connections and schedule", flush=True)
    clean = {k: v for k, v in os.environ.items() if k not in ("VUL_RECORD", "VUL_CHECK", "VUL_REPLAY")}
    baseline = None
    for route in ["reference", "sim", "rtl"] + (["circt"] if CIRCT else []):
        directory = (live if route == "reference" else imported) / route
        events = directory / "events.tsv"
        log = run("bash", "run.sh", cwd=directory, env=dict(clean, VUL_RECORD=str(events))).decode()
        lines = [line for line in log.splitlines() if "Output:" in line]
        assert lines == [f"{2*i}: Output: {i*(i-1)}" for i in range(10)], (route, lines)
        records = events.read_bytes().splitlines()
        assert [row for row in records if b"\tcommit\t" in row] == [
            f"{i}\tcommit\t1".encode() for i in range(20)], route
        if baseline is None:
            baseline = records
        for i, (actual, expected) in enumerate(zip(records, baseline, strict=True)):
            assert actual == expected, (route, i, actual, expected)
        print("A05 PASS prodcon", route, len(records), "events, 20 commits, 10 outputs", flush=True)
    if not CIRCT:
        print("A05 SKIP CIRCT (VUL_REGRESSION_CIRCT=0)")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="vulcpp2ir-") as tmp:
        work = Path(tmp)
        frontend(work)
        coverage(work, False)
        optional_fields(work)
        coverage(work, True)
        dependencies(work)
        formats(work)
        conflicts(work)
        no_generator(work)
        print("A04 PASS sample, old draft, malformed inputs, deterministic output, conflicts, "
              "output protection, smoke ROM, 0 generator calls", flush=True)
        prodcon(work)
