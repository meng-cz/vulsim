"""S08. Compare observable behavior of a live build and a separate static consumer."""
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
from tempfile import TemporaryDirectory

from generator_trace import read_vcd
from sample import ROOT
import static_checks
from tools.design_routes import BACKENDS, environment

BUILD = ROOT / "build"
SMOKE = "regression/smoke"
STAGES = "example/staged_pipeline"
ASYNC = "example/asyncqueue"
BREAK = "top.scale.writeback.stall_site == 1 && top::source.sent == 2"


def invoke(out, *args, stdin="", **settings):
    with TemporaryDirectory(dir=out.parent) as isolated:
        cwd = Path(isolated)
        (cwd / "tmp").mkdir()
        env = environment(cwd)
        for key in ("VUL_RECORD", "VUL_CHECK", "VUL_REPLAY", "VULCOMP_DRIVER_MODE"):
            env.pop(key, None)
        # Keep the smoke stimulus at 91 cycles even during full regression.
        env.update(VUL_REGRESSION_LEVEL="lite", **settings)
        result = subprocess.run(args, input=stdin, env=env, cwd=out, text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
        if result.returncode:
            raise AssertionError(f"{args} exited {result.returncode}\n{result.stdout[-4000:]}")
        return result.stdout


def extend_smoke(project):
    # Exercise a signed field in an array of structures and shift the next
    # field's packed offset. On replay the driver's wide inputs are all wrong.
    def replace(file, old, new):
        path = project / file
        text = path.read_text()
        assert text.count(old) == 1, (path, old)
        path.write_text(text.replace(old, new))

    replace("header.uh", "STRUCT(Arithmetic) {",
            "STRUCT(ByteCell) { int8_t data; };\nSTRUCT(Arithmetic) {\n    ByteCell cells[2];")
    replace("Smoke.vul", "    out = s;", "    s.cells[1].data = int8_t(y);\n    out = s;")
    replace("Main.utb", "        adc64(Cat",
            '        if (std::getenv("VUL_REPLAY")) adc64(Int<65>(0), Int<64>(0), sum);\n'
            '        else adc64(Cat')


def generate(work, case, route):
    options = ["--journal"]
    with TemporaryDirectory(dir=work) as inputs:
        source = Path(inputs)
        for name in ("vullib", "config"):
            shutil.copytree(ROOT / name, source / name)
        project = shutil.copytree(ROOT / case, source / "design")
        if case == SMOKE:
            extend_smoke(project)
            options += ["--trace", "*"]
        if case == STAGES and route == "sim":
            options += ["--trace", "top.scale,top::source.sent,top::source.issue,top.sink",
                        "--break", BREAK, "--break-cycles", "2"]
        static_checks.isolated(BUILD / "vulstatic_producer", work, source, work, route, *options)

    package = work / "snapshot"
    doc = static_checks.manifest(package)
    static_checks.check(case + "/Main.utb", doc, route)
    assert doc["target"]["journal"] and any(f["path"] == "vullib/runtime/journal.hpp" for f in doc["files"])

    def consume(dest):
        log = static_checks.isolated(BUILD / "vulstatic_consumer", work, package, work / dest)
        assert f"snapshot={doc['snapshotId']}" in log, log
        static_checks.compare(work / "reference", work / dest, route)

    if case == STAGES and route == "sim":
        debug = package / "debug.json"
        if not debug.exists():
            debug.write_text(json.dumps({"snapshotId": doc["snapshotId"], "locations": [
                {"pointer": "/definitions/0", "uri": "design/Top.vul", "line": 1, "column": 1}]}))
        consume("with-debug")
        debug.unlink()
    consume("offline")
    return doc


def check_resources(doc):
    logic = doc["definitions"][0]["implementation"]["logic"]
    objects = {obj["name"]: obj for obj in logic["objects"]}
    assert {obj["kind"] for obj in objects.values()} == {
        "register", "wire", "bram", "rom", "queue", "set", "map", "priorityQueue",
        "priorityMap", "idPool", "linkedList"}
    assert {obj["role"] for obj in objects.values() if obj["kind"] == "register"} == {
        "ordinary", "input", "output", "inputValid", "outputValid"}
    assert {(obj["kind"], obj["sync"]) for obj in objects.values() if "sync" in obj} == {
        ("set", False), ("set", True), ("map", False), ("map", True)}
    for name, mode, ports in (("single", "1rw", 1), ("bank", "generic", 2)):
        bram = objects[name]
        assert bram["mode"] == mode and bram["readPorts"] == bram["writePorts"] == ports, bram
    for name, expr, bits in (("lines", "key.id", 1), ("events", "key.due", 8)):
        key = objects[name]["hash"]
        assert key["expr"] == {"lang": "vulcpp", "text": expr}
        assert static_checks.ref(doc["types"], key["type"])["bits"] == bits
    types = {t["name"]: t for t in doc["types"]}
    pair = types["Pair"]
    assert pair["kind"] == "alias" and pair["dims"] == [2] and pair["bits"] == 64
    assert types["Phase"]["items"] == [{"name": "Open", "value": "2", "explicit": True},
                                       {"name": "Closed", "value": "3", "explicit": False}]
    cells, following = types["Arithmetic"]["members"][:2]
    assert cells["dims"] == [2] and static_checks.ref(doc["types"], cells["type"]) == types["ByteCell"]
    assert cells["bitOffset"] == 0 and following["bitOffset"] == 16
    trace = doc["inputs"]["trace"]
    assert {s["kind"] for s in trace["signals"]} == {"stage", "register", "argument", "response", "return", "call"}
    assert not trace["breaks"] and "history" not in trace


def check_breakpoint(doc):
    trace = doc["inputs"]["trace"]
    bp, = trace["breaks"]
    assert bp["display"] == BREAK and trace["history"] == "2"
    stall, sent = bp["conditions"]
    for cond, instance, name, value, sampled in (
            (stall, "I0", "scale.writeback.stall_site", 1, True),
            (sent, "I1", "sent", 2, False)):
        signal = trace["signals"][cond["signal"]]
        assert (signal["instance"], signal["path"]) == (instance, name), signal
        assert cond["expectedBits"] == f"{value:032b}" and cond["requireSample"] == sampled
    site = trace["signals"][stall["signal"]]
    tick = doc["definitions"][0]["implementation"]["logic"]["ticks"][site["slot"]]
    assert site["kind"] == "stage" and len(tick["stage"]["stopSites"]) == 1


def compare_lines(expected, actual, label):
    for i, (left, right) in enumerate(zip(expected, actual), 1):
        if left != right:
            raise AssertionError(f"{label} row {i}: expected {left!r}, got {right!r}")
    assert len(actual) == len(expected), (label, len(expected), len(actual))


def execute(work, case, route, dest):
    out = work / dest
    command = [out / "run.sh"]
    if route == "sim":
        command = [out / "Main"]
        invoke(out, *shlex.split(os.getenv("CXX", "c++")), "-std=c++20", "-O0", "main.cpp", "-I.", "-o", "Main")
    journal = out / "events.tsv"
    window = out / "window.vcd"
    has_break = case == STAGES and route == "sim"
    text = invoke(out, *command, stdin=f"d\n{window}\nc\n" if has_break else "", VUL_RECORD=journal)
    rows = journal.read_text().splitlines()
    cycles, resets = {SMOKE: (91, [0, 16, 32, 57, 67]), ASYNC: (637, [0, 37]), STAGES: (7, [0])}[case]
    assert rows[-1] == f"{cycles}\tend\t1" and sum(row.endswith("\tcommit\t1") for row in rows) == cycles
    assert [int(row.split("\t")[0]) for row in rows if row.endswith("\treset\t1")] == resets
    if case == STAGES:
        assert "STAGED registered PASS" in text
        assert [row for row in rows if "service.sink[0].accepted" in row] == [
            f"{i}\tservice.sink[0].accepted\t{int(i != 2)}" for i in range(2, 6)]
    if has_break:
        assert re.findall(r"Hit at cycle (\d+)", text) == ["3"] and BREAK in text, text
        widths, samples = read_vcd(window, timed=True)
        assert samples["logic.top.scale.writeback.stall_site"] == [(0, 0), (3, 1)]
        assert samples["logic.top.source.sent"] == [(0, 1), (2, 2)]
        assert samples["logic.top.source.issue.__return__"] == [(0, 1), (3, 0)]
        return rows, (widths, samples)
    if case == SMOKE:
        assert "Smoke passed 91 cycles" in text
        assert "68\trequest.adc64[0].arg.x\t" + "1" * 65 in rows
        assert "68\trequest.adc64[0].resp.sum\t1" + "0" * 64 in rows
        assert "69\trequest.adc64[0].arg.y\t" + "1" * 64 in rows
        widths, samples = read_vcd(out / "trace.vcd", timed=True)
        assert widths["logic.top.adc64.sum"] == 65 and (69, 1 << 64) in samples["logic.top.adc64.sum"]
        assert (74, 128) in samples["logic.top.alu.out.cells[1].data"]
        assert samples["logic.top.result"] == [
            (cycle + offset, value) for cycle in resets for offset, value in ((1, 0), (3, 7))]
        if dest == "offline":
            log = invoke(out, *command, VUL_REPLAY=work / "reference/events.tsv")
            assert "Smoke passed 91 cycles" in log, log
            assert read_vcd(out / "trace.vcd", timed=True) == (widths, samples)
        return rows, (widths, samples)
    return rows, None


def run(work: Path, lite: bool):
    staged = None
    for case in (SMOKE, ASYNC, STAGES):
        routes = BACKENDS if case == STAGES and not lite else ("sim",)
        for route in routes:
            folder = work / f"{Path(case).name}-{route}"
            folder.mkdir()
            doc = generate(folder, case, route)
            if case == SMOKE:
                check_resources(doc)
            elif case == ASYNC:
                objects = doc["definitions"][0]["implementation"]["logic"]["objects"]
                stream, = [obj for obj in objects if obj["name"] == "stream"]
                assert stream["kind"] == "asyncQueue" and (stream["enqWidth"], stream["deqWidth"]) == (3, 2)
            elif route == "sim":
                check_breakpoint(doc)
            expected, vcd = execute(folder, case, route, "reference")
            actual, replay = execute(folder, case, route, "offline")
            compare_lines(expected, actual, folder)
            if vcd:
                widths, samples = vcd
                assert widths == replay[0] and len(widths) == len(doc["inputs"]["trace"]["signals"])
                for signal, changes in samples.items():
                    compare_lines(changes, replay[1][signal], signal)
            if case == STAGES:
                if staged is None:
                    staged = expected
                compare_lines(staged, actual, route)
            print(f"S08 {case} {route} PASS ({len(actual)} journal events, {len(vcd[0]) if vcd else 0} signals)",
                  flush=True)
