"""Capture live inputs, destroy them and rebuild with frontend-free executables."""
import base64
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from tools.cxx import compiler, compiler_env

ROOT = Path(__file__).resolve().parents[1]
BIN = ROOT / "build"
CORE = Path(os.getenv("VUL_REPLAY_CORE_BIN", BIN / "vulcore_consumer")).resolve()


def invoke(cmd, cwd, reject=None):
    env = compiler_env(TMPDIR=str(cwd / "tmp") if cwd != ROOT else tempfile.gettempdir(),
                       HOME=str(cwd) if cwd != ROOT else os.environ["HOME"], MAKEFLAGS="-j1")
    result = subprocess.run(cmd, cwd=cwd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    if reject is not None:
        assert result.returncode and reject in result.stdout, result.stdout[-2000:]
    elif result.returncode:
        raise AssertionError(f"{cmd} failed\n{result.stdout[-2500:]}")
    return result.stdout


def prepare(source, name):
    design = source / "design"
    if name.startswith("counter"):
        source.mkdir()
        return
    if name == "rom":
        shutil.copytree(ROOT / "regression/smoke", design)
        (design / "board").mkdir()
        (design / "board/data.hex").write_text("22\n")
        (design / "data.hex").write_text("11\n")
        top = design / "Smoke.vul"
        top.write_text(top.read_text().replace("data.hex", "board/data.hex"))
        return
    if name == "generated":
        shutil.copytree(ROOT / "example-component/GeneratedCounter/tests", design)
        pkg = "GeneratedCounter"
    else:
        shutil.copytree(ROOT / "example" / name, design)
        if name != "component_variants":
            return
        pkg = "StepCounter"
    package = source / "library" / pkg
    shutil.copytree(ROOT / "example-component" / pkg, package)
    if name == "component_variants":
        sim = package / "sim"
        private = sim / "private"
        private.mkdir()
        (sim / "Accumulator.vul").rename(private / "Accumulator.vul")
        for path, word in [(sim / "Counting.vul", "11"), (private / "Accumulator.vul", "22")]:
            (path.parent / "table.hex").write_text(word + "\n")
            path.write_text("ROM(coeff, 8, 2, init=table.hex);\n" + path.read_text())
        manifest = package / "manifest.json"
        data = json.loads(manifest.read_text())
        data["simulation"][1]["files"] = ["sim/private/Accumulator.vul", "sim/table.hex", "sim/private/table.hex"]
        manifest.write_text(json.dumps(data))


def digest(doc):
    encoded = json.dumps(doc, sort_keys=True, separators=(",", ":"), ensure_ascii=False)
    return hashlib.sha256(encoded.encode()).hexdigest()


def seal(doc):
    doc.pop("snapshotId", None)
    doc["unitDigests"]["design"] = digest(doc["design"])
    for group in ("modules", "package_units", "packages"):
        for name, unit in doc[group].items():
            doc["unitDigests"][group + "/" + name] = digest(unit)
    doc["snapshotId"] = digest(doc)


def code(plain, encode=None):
    if encode is None:
        encode = "\r" in plain or "\n" in plain
    if encode:
        return {"lang": "vulcppb64", "text": base64.b64encode(plain.encode()).decode()}
    return {"lang": "vulcpp", "text": plain}


def check_view(reference, sandbox):
    path = sandbox / "view.json"
    recv, = [r["ready"]["recv"] for r in reference["instances"] if "recv" in r.get("ready", {})]
    assert recv == [code("return (((cycle & 1) == 0));\n")]
    tricky = '中文🙂\r\n\t"\\  \n\n'
    lines = ["YWJj", code("YWJj", False), code("abc", True), code("YWJj", True),
             code(tricky, False), "", "a\rb"]
    view = {"instances": [{}, {"ready": {"a/~": lines, "empty": []}}]}
    path.write_text(json.dumps(view))
    actual = json.loads(invoke([CORE, "--view", path], sandbox))
    lines[:] = [code(s) for s in ("YWJj", "YWJj", "abc", "YWJj", tricky, "", "a\rb")]
    assert actual == view
    path.write_text(json.dumps(actual))
    assert json.loads(invoke([CORE, "--view", path], sandbox)) == actual
    for bad, field in [({"text": "abc"}, "lang"), ({"lang": "VulCPP", "text": ""}, "lang"),
                       ({"lang": "vulcpp", "text": 3}, "text"), ({**code(""), "x": ""}, "x")]:
        lines[2] = bad
        path.write_text(json.dumps(view))
        invoke([CORE, "--view", path], sandbox, "IR_JSON at /instances/1/ready/a~1~0/2/" + field)
    path.write_text('{"instances":[{"ready":{"s":[{"lang":"vulcpp","text":"","text":""}]}}]}')
    invoke([CORE, "--view", path], sandbox, "IR_JSON at /instances/0/ready/s/0/text")


def code_fields(doc):
    """Yield (container, key, JSON pointer) in each of the three snapshot scopes."""
    def walk(node, path):
        for key in ("body", "reset", "init"):
            if node.get(key) is not None:
                yield node, key, path + "/" + key
        if "ready" in node.get("attrs", {}):
            yield node["attrs"], "ready", path + "/attrs/ready"
        if node.get("hash") is not None:
            yield node["hash"], "expr", path + "/hash/expr"
        for key in ("units", "decls", "endpoints", "states"):
            for i, child in enumerate(node.get(key, [])):
                yield from walk(child, f"{path}/{key}/{i}")

    yield from walk(doc["design"]["document"], "/design/document")
    for group in ("modules", "package_units"):
        for name, unit in doc[group].items():
            escaped = name.replace("~", "~0").replace("/", "~1")
            path = f"/{group}/{escaped}"
            if group == "modules":
                unit, path = unit["design"], path + "/design"
            yield from walk(unit["document"], path + "/document")


def check_vectors(doc, edited, sandbox, name):
    # Replace one active body in each scope with an exact codec test vector.
    # Inspect the emitted text directly. The probe tokens are not programs.
    headers = ({"design": "sim.decl.hpp", "modules": "sim/top/cons.impl.hpp"} if name == "prodcon"
               else {"design": "sim/top.impl.hpp", "package_units": "sim/top/lanes.impl.hpp"})
    first = {}
    for obj, key, path in code_fields(doc):
        if key == "body":
            first.setdefault(path.split("/")[1], obj)
    assert first.keys() == headers.keys()
    for i, (item, expected) in enumerate([(code("YWJj"), "YWJj"), (code("abc", True), "abc"),
                                           (code("YWJj", True), "YWJj")]):
        for obj in first.values():
            obj["body"] = item
        seal(doc)
        (edited / "manifest.json").write_text(json.dumps(doc))
        out = sandbox / f"vector-{doc['format']}-{i}"
        invoke([BIN / "vulsim_consumer", edited, out], sandbox)
        for header in headers.values():
            assert expected in (out / header).read_text().splitlines(), (header, item)


def formats(snapshot, sandbox, reference, name):
    original = (snapshot / "manifest.json").read_text()
    for version in (1, 2):
        doc = json.loads(original)
        assert doc["format"] == 2
        doc["format"] = version
        scopes, tags = set(), set()
        for obj, key, path in code_fields(doc):
            scopes.add(path.split("/")[1])
            item = obj[key]
            b64 = item["lang"] == "vulcppb64"
            plain = base64.b64decode(item["text"], validate=True).decode() if b64 else item["text"]
            assert item == code(plain)
            if version == 1 and key in ("ready", "expr"):
                obj[key] = plain
            else:
                obj[key] = code(plain, not b64 if version == 2 else False)
                tags.add(obj[key]["lang"])
        assert scopes == {"design", "modules" if name == "prodcon" else "package_units"}
        if version == 2:
            assert tags == {"vulcpp", "vulcppb64"}
        seal(doc)
        edited, copied = sandbox / f"v{version}", sandbox / f"copy{version}"
        shutil.copytree(snapshot, edited)
        manifest = edited / "manifest.json"
        manifest.write_text(json.dumps(doc))
        assert json.loads(invoke([CORE, edited, "--copy", copied], sandbox)) == reference
        assert json.loads((copied / "manifest.json").read_text()) == doc
        out = sandbox / f"out{version}"
        invoke([BIN / "vulsim_consumer", copied, out], sandbox)
        for header in (out / "sim").rglob("*.impl.hpp"):
            assert header.read_bytes() == (snapshot.parent / "reference" / header.relative_to(out)).read_bytes()
        if version == 1:
            # A tagged v1 member follows its own lang, even in a legacy string position.
            for obj, key, _ in code_fields(doc):
                obj[key] = code(obj[key] if isinstance(obj[key], str) else obj[key]["text"], True)
            seal(doc)
            manifest.write_text(json.dumps(doc))
            assert json.loads(invoke([CORE, edited], sandbox)) == reference
        check_vectors(doc, edited, sandbox, name)

    for scope in scopes:
        doc = json.loads(original)
        obj, key, path = next((obj, key, path) for obj, key, path in code_fields(doc)
                              if path.startswith("/" + scope + "/") and
                              (scope != "modules" or key == "ready"))
        obj[key] = {"lang": "vulcppb64", "text": "Zh=="}
        manifest.write_text(json.dumps(doc))
        invoke([CORE, edited], sandbox, "invalid design" if scope == "design" else "invalid unit " + scope)
        previous = doc["snapshotId"]
        seal(doc)
        doc["snapshotId"] = previous
        manifest.write_text(json.dumps(doc))
        invoke([CORE, edited], sandbox, "manifest digest mismatch")
        for text in ("Zh==", "A===", "YWJj\n", "/w==", "AA=="):
            obj[key]["text"] = text
            seal(doc)
            manifest.write_text(json.dumps(doc))
            invoke([CORE, edited], sandbox, "IR_JSON at " + path + "/text")
        obj[key] = "true"
        seal(doc)
        manifest.write_text(json.dumps(doc))
        invoke([CORE, edited], sandbox, "IR_JSON at " + path)


def damage(snapshot, sandbox):
    for mode, error in (("delete", "missing dependency"), ("change", "damaged dependency"),
                        ("version", "incompatible manifest version"), ("toolchain", "incompatible toolchain"),
                        ("unit", "invalid unit modules/"), ("unit_type", "invalid unit modules/"),
                        ("missing_hash", "missing unit digest modules/"),
                        ("duplicate", "IR_JSON at /format"), ("lock_type", "component resolution mismatch")):
        broken = sandbox / mode
        shutil.copytree(snapshot, broken)
        blob = next((broken / "blobs").iterdir())
        if mode == "delete":
            blob.unlink()
        elif mode == "change":
            blob.write_bytes(blob.read_bytes() + b"!")
        else:
            manifest = broken / "manifest.json"
            doc = json.loads(manifest.read_text())
            if mode == "version":
                doc["format"] += 1
            elif mode == "toolchain":
                doc["llvm"] = "incompatible"
            elif mode == "unit":
                doc["modules"].pop(next(iter(doc["modules"])))
            elif mode == "unit_type":
                doc["unitDigests"]["modules/" + next(iter(doc["modules"]))] = None
            elif mode == "missing_hash":
                del doc["unitDigests"]["modules/" + next(iter(doc["modules"]))]
            elif mode == "lock_type":
                # Keep the manifest consistent so replay reaches the component lock check.
                doc["component_lock"] = {}
                seal(doc)
            content = json.dumps(doc)
            manifest.write_text('{"format":2,' + content[1:] if mode == "duplicate" else content)
        invoke([CORE, broken], sandbox, error)


def run(root, name, backend):
    case = root / (name + "-" + backend)
    source, result, sandbox = case / "live", case / "result", case / "isolated"
    (sandbox / "tmp").mkdir(parents=True)
    prepare(source, name)
    invoke([BIN / "vulir_producer", source, result, name, backend], ROOT)
    if name in ("prodcon", "component_variants", "generated"):
        cli = result / "cli"
        tool = BIN / ("vulsimgen" if backend == "sim" else "vulrtlgen")
        command = [tool, "-m", source / "design/Main.utb", "-o", cli]
        if name == "prodcon":
            command += ["--journal"]
        else:
            command += ["-C", source / "library", "--trust", source / "library", "--cache", source / "cache"]
        invoke(command, ROOT)
        if name != "prodcon":
            assert (cli / "components.lock.json").read_bytes() == (result / "reference/components.lock.json").read_bytes()
    shutil.rmtree(source)
    snapshot = result / "snapshot"
    reference = json.loads((result / "reference.json").read_text())
    for _ in range(2):
        summary = json.loads(invoke([CORE, snapshot], sandbox))
        assert reference == summary, (name, backend)
    instances = summary["instances"]
    if name in ("prodcon", "component_variants") and backend == "sim":
        formats(snapshot, sandbox, reference, name)
    if name == "prodcon":
        assert len(instances[0]["connections"]) == 2 and instances[0]["update_seq"]
        assert any("recv" in row.get("ready", {}) for row in instances)
        if backend == "sim":
            check_view(reference, sandbox)
        damage(snapshot, sandbox)
    if name.startswith("counter"):
        assert instances[0]["spec"]["queries"][0]["width"] == int(name[7:])
    if name == "component_variants":
        lanes = [row for row in instances if row["module"] == "StepCounter"]
        assert len(lanes) == 3
        for i, lane in enumerate(lanes):
            assert lane["indices"] == [i] and lane["parameters"]["STEP"] == i
            assert lane["parameters"]["DELTA"] == i * 2 and lane["implementation"]
    if name == "generated":
        assert len(json.loads((snapshot / "manifest.json").read_text())["generated"]) == 2
    output = sandbox / "out"
    tool = BIN / ("vulsim_consumer" if backend == "sim" else "vulrtl_consumer")
    invoke([tool, snapshot, output], sandbox)
    paths = lambda tree: {f.relative_to(tree) for f in tree.rglob("*") if f.is_file()}
    assert paths(output) == paths(result / "reference"), name
    for path in paths(output):
        if path.suffix in (".hex", ".mem") or path.name == "components.lock.json":
            assert (output / path).read_bytes() == (result / "reference" / path).read_bytes()
    if name == "rom":
        if backend == "sim":
            invoke([tool, result / "refreshed", sandbox / "new"], sandbox)
            assert (sandbox / "new/board/data.hex").read_bytes() == b"33\n"
        if backend == "release":
            assert "8'h22" in (output / "sim/top.sv").read_text()
        else:
            assert (output / "board/data.hex").read_bytes() == b"22\n"
    if name.startswith("counter") and backend != "sim":
        assert f"[{int(name[7:])-1}:0] readValue__query__" in (output / "top.sv").read_text()
    if name in ("prodcon", "component_variants", "generated"):
        if backend == "rtl":
            def ports(tree):
                return (tree / "sim/top.sv").read_text().split(");", 1)[0]
            assert ports(cli) == ports(result / "reference") == ports(output)
        if backend == "sim" and name == "component_variants":
            assert (output / "components/StepCounter/sim/table.hex").read_bytes() == b"11\n"
            assert (output / "components/StepCounter/sim/private/table.hex").read_bytes() == b"22\n"
    if name == "prodcon" and backend == "sim":
        # Even two emissions in the same second must catch a wall-clock prelude.
        header = Path("sim/top.impl.hpp")
        replayed = (output / header).read_bytes()
        assert b"// Generated on:" not in replayed.split(b"#pragma once", 1)[0]
        assert replayed == (result / "reference" / header).read_bytes()
        subprocess.run([compiler(), "-std=c++20", "-O0", "main.cpp", "-I.", "-o", "Main"], cwd=output, check=True)
        events = output / "events.tsv"
        lines = subprocess.check_output([output / "Main"], cwd=output, text=True,
                                        env=dict(os.environ, VUL_RECORD=str(events))).splitlines()
        assert sum("commit" in line for line in events.read_text().splitlines()) == 20
        assert [line for line in lines if "Output:" in line] == [f"{2*i}: Output: {i*(i-1)}" for i in range(10)]
    print(name, backend, "PASS", "offline describe=0 generate=0 cache_hits=0", flush=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="vulir-replay-") as tmp:
        for test in ("prodcon", "counter8", "counter13", "rom", "component_variants", "generated"):
            for route in ("sim", "rtl"):
                run(Path(tmp), test, route)
        run(Path(tmp), "rom", "release")
        if os.environ.get("VUL_REGRESSION_CIRCT", "1") != "0":
            run(Path(tmp), "counter13", "circt")
