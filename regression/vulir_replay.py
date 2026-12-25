"""Capture live inputs, destroy them and rebuild with frontend-free executables."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BIN = ROOT / "build"
CORE = Path(os.getenv("VUL_REPLAY_CORE_BIN", BIN / "vulcore_consumer")).resolve()


def invoke(cmd, cwd, reject=None):
    result = subprocess.run(cmd, cwd=cwd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            env=dict(os.environ, TMPDIR=str(cwd / "tmp") if cwd != ROOT else tempfile.gettempdir(), HOME=str(cwd) if cwd != ROOT else os.environ["HOME"], MAKEFLAGS="-j1"))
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


def damage(snapshot, sandbox):
    for mode, error in (("delete", "missing dependency"), ("change", "damaged dependency"),
                        ("version", "incompatible manifest version"), ("toolchain", "incompatible toolchain"),
                        ("unit", "invalid unit modules/"), ("unit_type", "invalid unit modules/"),
                        ("lock_type", "component resolution mismatch")):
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
            elif mode == "lock_type":
                # Keep the manifest consistent so replay reaches the component lock check.
                doc["component_lock"] = {}
                del doc["snapshotId"]
                encoded = json.dumps(doc, sort_keys=True, separators=(",", ":"), ensure_ascii=False)
                doc["snapshotId"] = hashlib.sha256(encoded.encode()).hexdigest()
            manifest.write_text(json.dumps(doc))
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
    if name == "prodcon":
        assert len(instances[0]["connections"]) == 2 and instances[0]["update_seq"]
        assert any("recv" in row.get("ready", {}) for row in instances)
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
        subprocess.run(["c++", "-std=c++20", "-O0", "main.cpp", "-I.", "-o", "Main"], cwd=output, check=True)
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
