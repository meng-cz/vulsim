#!/usr/bin/env python3
"""Drive vulcomp new --interactive in a PTY and compare generated packages with v1 fixtures."""
import argparse
from contextlib import contextmanager
import errno
import fcntl
import filecmp
import json
import os
from pathlib import Path
import pty
import resource
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import termios
import time

from tools.component_stubs import decode_code

FIXTURES = Path(__file__).resolve().with_name("component_wizard")
STATE = ".vulcomp-stubs.json"
SIM = "sim/Bridge.vul"
ESC, F2, DOWN, HOME, END = "\x1b", "\x1bOQ", "\x1bOB", "\x1bOH", "\x1bOF"
PREVIEW = "Package preview"
ERROR = "Cannot create component"
FORM = "Esc: Quit"


def run(work, *cmd, error=None, env=None):
    proc = subprocess.run(cmd, cwd=work, env=env, stdin=subprocess.DEVNULL, text=True,
                          capture_output=True, timeout=30)
    log = proc.stdout + proc.stderr
    assert "Traceback" not in log, log
    if error:
        assert proc.returncode != 0 and error in log, log
    else:
        assert proc.returncode == 0, log
    return proc


@contextmanager
def terminal(work, *cmd, env=None, error=False):
    """Wait for specific output between keystrokes, with no timing sleeps."""
    master, slave = pty.openpty()
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 42, 150, 0, 0))
    original = termios.tcgetattr(slave)
    settings = dict(env or os.environ, TERM="xterm", LINES="42", COLUMNS="150")

    def send(keys, *markers):
        if keys:
            os.write(master, keys.encode())
        deadline = time.monotonic() + 20
        out = bytearray()
        while True:
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([master], [], [], left)[0]:
                raise AssertionError(f"Timeout waiting for {markers or 'exit'}: {out[-1200:]!r}")
            try:
                chunk = os.read(master, 65536)
            except OSError as exc:
                if exc.errno != errno.EIO:
                    raise
                chunk = b""
            if not chunk:
                assert not markers, f"Exited before {markers}: {out[-1200:]!r}"
                return out
            out.extend(chunk)
            if markers and all(token.encode() in out for token in markers):
                return out

    proc = None
    try:
        try:
            proc = subprocess.Popen(cmd, cwd=work, env=settings, stdin=slave, stdout=slave, stderr=slave)
        finally:
            os.close(slave)
        yield send, proc.pid
        code = proc.wait(timeout=10)
        assert (code != 0) == error, (cmd, code)
        assert termios.tcgetattr(master) == original, "terminal settings not restored"
    finally:
        if proc is not None and proc.poll() is None:
            proc.kill()
            proc.wait()
        os.close(master)


def edit(value, initial=""):
    return "\n" + "\x7f" * len(initial) + value + "\n"


def argument(name, response=False):
    return "a" + ("\n" if response else "") + DOWN + edit(name) + F2


def bridge(rtl):
    keys = HOME + DOWN * 2 + ("\n" if rtl else "") + DOWN
    keys += "\nSTRUCT(Packet) {\n    uint32_t data;\n    bool valid;\n};\n" + F2
    keys += "p" + edit("unused") + F2 + END + "d"
    keys += "q" + edit("unused") + F2 + END + "d"
    keys += "p" + edit("LANES") + DOWN + edit("1 + 1", "0") + F2
    keys += "r" + edit("fetch") + DOWN + "\n" + DOWN + edit("LANES, 2")
    keys += argument("unused") + "d" + argument("addr") + argument("value", True) + argument("mask") + F2
    keys += "s" + edit("send") + DOWN + "\n" + DOWN + edit("LANES") + DOWN + edit("-3")
    keys += argument("data") + argument("result", True) + F2
    keys += "q" + edit("count") + DOWN + edit("uint16_t", "uint32_t") + F2
    for key, name in [("e", "push"), ("x", "pop")]:
        keys += key + edit(name) + DOWN + edit("Packet", "uint32_t") + DOWN + edit("LANES", "1") + F2
    return keys


def snapshot(root):
    return {p.relative_to(root).as_posix(): p.read_bytes() for p in root.rglob("*") if p.is_file()}


def compare_v1(actual, expected):
    assert actual.keys() == expected.keys(), actual.keys() ^ expected.keys()
    for name, data in expected.items():
        if name != STATE:
            assert actual[name] == data, name
    # The v2 baseline differs from the v1 fixture only in its version and VulCPP encoding.
    old = json.loads(expected[STATE])
    new = json.loads(actual[STATE])
    assert old["format_version"] == 1 and new["format_version"] == 2
    new["format_version"] = 1
    new["bases"][SIM] = decode_code(new["bases"][SIM])
    assert new == old


def golden(cli, work, mode):
    source = FIXTURES / mode
    expected = snapshot(source)
    preview = work / "preview.jsonl"
    rtl = mode == "sim-rtl"
    args = ["Stage", "--interactive", "-o", "out"] if rtl else ["--interactive"]
    dest = work / ("package" if rtl else "Bridge")
    with terminal(work, sys.executable, "-B", FIXTURES / "record.py", preview, cli, "new", *args) as (send, _):
        send("", FORM, "Stage" if rtl else "<module name>", "Output directory: out" if rtl else "Module name")
        send(("" if rtl else edit("Stage")) + bridge(rtl) + F2, PREVIEW, "sim/Stage.vul")
        assert not dest.exists()
        send(ESC, FORM)
        keys = HOME + edit("Bridge", "Stage")
        if rtl:
            keys += DOWN + edit("package", "out")
        send(keys + F2, PREVIEW, "sim/Bridge.vul")
        for index in range(len(expected)):
            send((DOWN if index else "") + "\n", "Arrows: Scroll")
            send(ESC, PREVIEW)
        viewed = [json.loads(line) for line in preview.read_text().splitlines()]
        assert len(viewed) == len(expected)
        shown = {name: text.encode() for name, text in viewed}
        compare_v1(shown, expected)
        assert set(work.iterdir()) == {preview}
        send(F2)
    assert set(work.iterdir()) == {preview, dest}
    actual = snapshot(dest)
    assert actual == shown
    print(f"A02 {mode} v2 preview matches disk and all {len(expected)} v1 fixture files after decoding")
    assert maintenance(cli, dest) == maintenance(cli, shutil.copytree(source, work / "v1"))
    print(f"A04 {mode} v1 and v2 stub checks, updates and conflicts passed")


def maintenance(cli, package):
    def stub(mode, error=None):
        proc = run(package.parent, cli, "stub", package, mode, "--json", error=error)
        return json.loads(proc.stdout)

    original = snapshot(package)
    assert stub("--check")["status"] == "OK"
    assert decode_code(stub("--diff")["diff"]) == ""
    assert snapshot(package) == original
    interface = package / "interface.vul"
    sim = package / SIM
    custom = 'return 42; // 手写 🌱 "\\n"\t  \r\n'
    sim.write_bytes(sim.read_bytes().replace(b"return {};\n", custom.encode()))
    interface.write_text(interface.read_text() + "QUERY(extra, uint32_t);\n")
    before = snapshot(package)
    stub("--check", "E_STALE")
    patch = stub("--diff")
    plain = decode_code(patch["diff"])
    assert "+QUERY_IMPL(extra)" in plain and "diffEncoding" not in patch
    command = [cli, "stub", package, "--diff"]
    report = package.parent / "report.json"
    for options in ([], ["--report", report], ["--report", report, "--json"]):
        report.unlink(missing_ok=True)
        proc = subprocess.run([*command, *options], cwd=package.parent, capture_output=True,
                              check=True, timeout=30)
        if "--json" in options:
            assert json.loads(proc.stdout) == patch
        else:
            assert proc.stdout == plain.encode()
        if "--report" in options:
            assert json.loads(report.read_bytes()) == patch
    assert snapshot(package) == before
    assert stub("--update")["status"] == "OK"
    assert custom.encode() in sim.read_bytes() and "QUERY_IMPL(extra)" in sim.read_text()
    updated = snapshot(package)
    baseline = json.loads(updated[STATE])
    assert baseline["format_version"] == 2
    generated = decode_code(baseline["bases"][SIM])
    assert "return 42;" not in generated and "QUERY_IMPL(extra)" in generated
    assert not stub("--update")["written"]
    assert snapshot(package) == updated
    if "rtl/Bridge.sv" in before:
        assert "extra__query__" in (package / "rtl/Bridge.sv").read_text()
    assert stub("--check")["status"] == "OK"
    interface.write_text(interface.read_text().replace("QUERY(count, uint16_t);", ""))
    before = snapshot(package)
    assert str(sim) in stub("--diff")["conflicts"]
    stub("--update", "E_CONFLICT")
    assert snapshot(package) == before
    return updated


def payloads(cli, work):
    package = shutil.copytree(FIXTURES / "sim-rtl", work / "Bridge")
    path = package / STATE
    state = json.loads(path.read_bytes())
    plain = '中文🌱\t"\\n"  \r\n\n'
    vectors = {
        "model.cpp": ({"lang": "vulcpp", "text": "YWJj"}, "YWJj"),
        "model.hpp": ({"lang": "vulcppb64", "text": "YWJj"}, "abc"),
        "model.cc": ({"lang": "vulcppb64", "text": "WVdKag=="}, "YWJj"),
        "header.uh": ({"lang": "vulcpp", "text": plain}, plain),
        "main.utb": ({"lang": "vulcppb64", "text": ""}, ""),
    }
    # v1 permits tagged code alongside its historical untagged file text.
    state["bases"].update({key: value for key, (value, _) in vectors.items()})
    state["bases"]["raw.h"] = "YWJj"
    path.write_text(json.dumps(state))
    command = [cli, "stub", package, "--json"]
    original = snapshot(package)
    run(work, *command, "--check")
    run(work, *command, "--diff")
    for mode, name in [("--diff", STATE), ("--check", "manifest.json"), ("--diff", SIM),
                       ("--check", "rtl/Bridge.sv")]:
        run(work, *command, mode, "--report", package / name, error="E_ARG")
    assert snapshot(package) == original
    run(work, *command, "--update")
    migrated = snapshot(package)
    new = json.loads(migrated[STATE])
    assert new["format_version"] == 2 and original | {STATE: migrated[STATE]} == migrated
    assert decode_code(new["bases"]["raw.h"]) == "YWJj"
    for key, (_, text) in vectors.items():
        assert decode_code(new["bases"][key]) == text
    # v2 accepts the same non-canonical mix, including multiline plain code.
    new["bases"].update({key: value for key, (value, _) in vectors.items()})
    new["bases"][SIM] = {"lang": "vulcpp", "text": state["bases"][SIM]}
    path.write_text(json.dumps(new))
    run(work, *command, "--update")
    assert snapshot(package) == migrated

    # Force real pending changes. A bad final file in the batch must leave
    # the existing implementation, SV, manifest and baseline untouched.
    with (package / "interface.vul").open("a") as interface:
        interface.write("QUERY(extra, uint32_t);\n")
    pointer = "/bases/z~0~1last.vul"
    valid = {"lang": "vulcppb64", "text": "YWJj"}
    bad = [
        ("YWJj", ""), (None, ""), ({"lang": "vulcpp"}, "/text"), ({"text": ""}, "/lang"),
        (dict(valid, lang="VulCpp"), "/lang"), (dict(valid, lang=1), "/lang"),
        (dict(valid, text=[]), "/text"), (dict(valid, extra=0), "/extra"),
        ({"lang": "vulcpp", "text": "\0"}, "/text"),
        *((dict(valid, text=text), "/text") for text in ("A===", "Zh==", "Y\nWJj", "/w==", "AA==")),
    ]

    def reject(data, where):
        path.write_bytes(data)
        before = snapshot(package)
        failed = run(work, *command, "--update", error="E_CONFLICT")
        assert "IR_JSON " + where + ":" in json.loads(failed.stdout)["error"]["message"], failed.stdout
        assert snapshot(package) == before

    for value, suffix in bad:
        new["bases"]["z~/last.vul"] = value
        reject(json.dumps(new).encode(), pointer + suffix)
    new["bases"]["z~/last.vul"] = valid
    raw = json.dumps(new).encode()
    reject(raw.replace(b'"z~/last.vul": {', b'"z~/last.vul": {"text":"",'), pointer + "/text")
    reject(raw.replace(b'"z~/last.vul":', b'"z~/last.vul": "", "z~/last.vul":'), pointer)
    reject(raw.replace(b'"format_version": 2', b'"format_version": 3'), "/format_version")
    reject(raw.replace(b'"z~/last.vul": {', b'"z~/last.vul": {"oops":"\xff",'), pointer + "/oops")
    before = snapshot(package)
    run(work, *command, "--diff", "--report", package / SIM, error="E_ARG")
    report = work / "diagnostic.json"
    run(work, *command, "--check", "--report", report, error="E_CONFLICT")
    assert pointer + "/oops" in json.loads(report.read_bytes())["error"]["message"]
    assert snapshot(package) == before
    print("A04 mixed v1/v2 code, canonical update, strict diagnostics and batch rollback passed")


def report_headers(work, dual, probe):
    config = work / "bindings/bridge.json"
    header = work / "include/types.uh"
    config.parent.mkdir()
    header.parent.mkdir()
    header.write_text("// external project declarations\n")
    data = {"module": "Bridge", "headers": ["../include/types.uh"]}
    config.write_text(json.dumps(data))
    args = [dual, "--config", config, "--check"]
    outside = work / "reports" / header.name
    probe(outside, *args, outside=True, error=None)
    probe(header, *args)
    probe(header, *args, "--typo", stage="arguments")
    probe(outside, *args, "--typo", outside=True, stage="arguments")
    probe(header, *args, "--param", "invalid")

    # Resolve aliases independently of the working directory and of the
    # package root. Keep the link itself intact as well as the header bytes.
    directory = work / "includes-alias"
    directory.symlink_to(header.parent)
    probe(directory / header.name, *args)
    alias = work / "alias.uh"
    alias.symlink_to(header)
    probe(alias, *args)
    assert alias.is_symlink() and alias.samefile(header)
    hardlink = work / "other.uh"
    hardlink.hardlink_to(header)
    probe(hardlink, *args)
    assert hardlink.samefile(header)
    hardlink.unlink()
    config.write_text(json.dumps(dict(data, module="Other")))
    probe(header, *args)


def report_roots(cli, work, probe):
    # Native indexing removes ".." before following the link, whereas
    # Path.resolve follows it first. Neither model has a stub baseline.
    roots = (Path("lib"), Path("else/lib"))
    for root in roots:
        run(work, cli, "new", "Bridge", "--template", "cpp-model", "-o", root / "package")
    (work / "else/anchor").mkdir()
    (work / "alias").symlink_to("else/anchor")
    args = ["Bridge", "-C", "alias/../lib", "--diff"]
    for root in roots:
        probe(root / "package/sim/Bridge.hpp", *args)
        probe(root / "result.json", *args, outside=True, error=None, success="STALE")

    # Only the enumerated (physical) library enables single-file discovery.
    singles = (Path("single"), Path("else/single"))
    for root in singles:
        run(work, cli, "new", "Bridge", "--single", "-o", root / "Bridge.vul")
    (work / "else/single/vul-library.json").write_text("{}")
    for root in singles:
        probe(root / "Bridge.vul", "Bridge", "-C", "alias/../single", "--diff")
        probe(root / "result.json", "Bridge", "-C", "alias/../single", "--diff",
              outside=True, error=None, success="STALE")

    # No module name on the command line or baseline on disk. Errors before
    # discovery completes must leave hand-written default output alone.
    target = Path("Bridge-stubs/sim/Bridge.vul")
    neighbor = Path("Bridge-stubs-neighbor/sim/Bridge.vul")
    for path in (target, neighbor):
        (work / path).parent.mkdir(parents=True)
    probe(neighbor, *args, outside=True, error=None, success="STALE")
    (work / target).write_text("// hand-written model\n")
    package = Path("lib/package")
    probe(target, package, "--single")
    probe(target, "-c", package, "--check", "--diff", stage="arguments")
    probe(neighbor, "-c", package, "--check", "--diff", outside=True, stage="arguments")
    (work / package / "manifest.json").write_text("{")
    probe(target, "-c", package, "--diff")
    probe(neighbor, "-c", package, "--diff", outside=True, stage="list")
    print("R1/R2 package and single-file library aliases, hand-written default output and sibling reports passed")


def report_protection(cli, work):
    library = work / "components"
    dual = library / "Bridge"
    cpp = work / "models/cpp-model"
    for template, package in (("dual", dual), ("cpp-model", cpp)):
        run(work, cli, "new", "Bridge", "--template", template, "-o", package)

    # Include registered files outside the standard layout, even a file
    # whose extension conveys nothing about its contents.
    baseline = dual / STATE
    state = json.loads(baseline.read_bytes())
    assert state["format_version"] == 2
    for name in ("sim/extra.hpp", "model.cpp", "custom/owned.data"):
        path = dual / name
        path.parent.mkdir(exist_ok=True)
        path.write_text("// " + name)
        state["bases"][name] = (path.read_text() if name.endswith(".data") else
                                {"lang": "vulcpp", "text": path.read_text()})
    baseline.write_text(json.dumps(state))

    (work / "reports").mkdir()

    def probe(report, *args, outside=False, error="E_ARG", stage=None, success="OK"):
        for option in (["--report", report], [f"--report={report}"]):
            before = snapshot(work)
            entries = set(work.rglob("*"))
            proc = run(work, cli, "stub", *args, *option, "--json", error=error)
            result = json.loads(proc.stdout)
            assert result["status"] == ("FAIL" if error else success), result
            if error:
                assert result["error"]["code"] == error, result
            if stage:
                assert result["stage"] == stage, result
            if outside:
                assert json.loads((work / report).read_bytes()) == result
                (work / report).unlink()
            assert set(work.rglob("*")) == entries and snapshot(work) == before, (args, option)

    # R1. Verify the package is usable and that an independent report can
    # share a protected basename, including at the library root.
    probe(work / "reports/manifest.json", dual, "--diff", outside=True, error=None)
    probe(library / "result.json", "Bridge", "-C", library, "--check", outside=True, error=None)
    probe(dual / "sim/extra.hpp", dual, "--diff")
    probe(dual / "model.cpp", dual, "--check")
    probe(dual / "custom/owned.data", "Bridge", "-c", dual, "--check")
    probe(dual / "tests/Main.utb", dual, "--diff")
    probe(dual / "tests/Top.vul", "Bridge", "-C", library, "--diff")
    probe(cpp / "sim/Bridge.hpp", cpp, "--diff")

    # No baseline or conventional package/source name for library discovery.
    manifest = cpp / "manifest.json"
    model = json.loads(manifest.read_bytes())
    source = next(impl for impl in model["implementations"] if impl["kind"] == "cpp_model")
    renamed = cpp / "custom/Source.h"
    renamed.parent.mkdir()
    (cpp / source["source"]).rename(renamed)
    source["source"] = renamed.relative_to(cpp).as_posix()
    manifest.write_text(json.dumps(model))
    run(work, cli, "stub", "Bridge", "-C", cpp.parent, "--diff")
    probe(renamed, "Bridge", "-C", cpp.parent, "--diff")

    # R2. An argument error must retain its diagnostic without writing it
    # over an input. Independent error reports are still supported.
    for target, flags in ((baseline, ["--check", "--diff"]), (dual / "interface.vul", ["--typo"])):
        probe(target, dual, *flags, stage="arguments")
        probe(work / "reports" / target.name, dual, *flags, outside=True, stage="arguments")
    probe(renamed, "Bridge", "-C", cpp.parent, "--typo", stage="arguments")
    report_headers(work, dual, probe)

    # A pending update must be refused before writing any of the planned files.
    with (dual / "interface.vul").open("a") as interface:
        interface.write("QUERY(extra, uint32_t);\n")
    run(work, cli, "stub", dual, "--check", error="E_STALE")
    probe(dual / "model.cpp", dual, "--update")
    updated = run(work, cli, "stub", dual, "--update", "--json")
    assert str(dual / SIM) in json.loads(updated.stdout)["written"], updated.stdout
    probe(work / "candidate/manifest.stub.json", dual, "-o", work / "candidate")
    probe(work / "Bridge-stubs/sim/Bridge.vul", dual)

    baseline.write_text("{")
    probe(dual / "sim/extra.hpp", dual, "--diff")
    probe(work / "reports" / STATE, dual, "--check", outside=True, error="E_CONFLICT", stage="stub-read")
    broken = shutil.copytree(FIXTURES / "sim", work / "unrelated-directory-name")
    (broken / "manifest.json").write_text("{")
    for name in snapshot(broken):
        probe(broken / name, broken, "--check")
    probe(work / "reports/manifest.json", broken, "--diff", outside=True, stage="list")
    report_roots(cli, work, probe)
    print("R1/R2 stub reports protected across valid, invalid and failed discovery paths")


def write_diagnostics(cli, work):
    # R3. The second file sorts last as well as appearing last in the request.
    batch = {"module": "Bridge", "active": True, "backends": ["sim"],
             "bases": {"sim/first.cpp": "ok\n", "sim/z~/last.cpp": "bad\0"}}
    for action, payload, pointer in (("stub-write", batch, "/bases/sim~1z~0~1last.cpp/text"),
                                     ("stub-patch", "bad\0", "/diff/text")):
        proc = subprocess.run([cli.with_name("vulcomp-core"), action], cwd=work,
                              input=json.dumps(payload), text=True, capture_output=True, timeout=30)
        assert proc.returncode == 1 and not proc.stderr, proc
        result = json.loads(proc.stdout)
        assert set(result) == {"error"} and result["error"]["code"] == "E_CONFLICT", result
        assert result["error"]["message"].startswith(f"IR_JSON {pointer}:"), result
        assert proc.stdout.count("IR_JSON") == 1 and not any(work.iterdir()), proc
    print("R3 native stub writes and patches reject NUL with a single precise diagnostic")


def argument_errors(cli, work):
    for flags in [("--template", "shared"), ("--single",), ("--param", "N=3"), ("--type", "T=bool"),
                  ("--backend", "sim"), ("--jobs", "1"), ("--report", "report"), ("--json",)]:
        proc = run(work, cli, "new", "Stage", "--interactive", *flags, error="--interactive")
        if "--json" in flags:
            assert json.loads(proc.stdout)["error"]["code"] == "E_ARG"
    run(work, cli, "list", "--interactive", error="--interactive")
    run(work, cli, "new", "Stage", "--interactive=true", "--report=report", error="--interactive")
    assert not any(work.iterdir())
    print("A01 argument conflicts passed")


def commands(cli, work):
    with terminal(work, cli, "new", "Default") as (send, _):
        assert json.loads(send(""))["template"] == "shared"

    # Simulate a Python installation missing curses without changing the host.
    (work / "curses.py").write_text('raise ImportError("unavailable")\n')
    env = dict(os.environ, PYTHONPATH=str(work), PYTHONDONTWRITEBYTECODE="1")
    with terminal(work, cli, "new", "--interactive", env=env, error=True) as (send, _):
        out = send("")
        assert b"curses" in out and b"Traceback" not in out, out
    run(work, cli, "new", "Stage", env=env)
    assert (work / "Stage/behavior.vul").exists()
    data = run(work, cli, "inspect", "Stage", "--json", env=env)
    assert json.loads(data.stdout)["component"] == "Stage"
    print("A01 missing curses and non-interactive commands passed")


def validation(cli, work):
    with terminal(work, cli, "new", "__vul_bad", "--interactive") as (send, _):
        send("", FORM)
        send(F2, ERROR, "module name")
        send(ESC, FORM)
        keys = edit("Test", "__vul_bad") + "r" + edit("read") + argument("arg") + argument("arg", True) + F2
        send(keys + F2, ERROR, "Duplicate argument")
        send(ESC, FORM)
        send(END + "dp" + edit("N") + DOWN + edit("1;", "0") + F2 + F2, ERROR, "parameter default")
        send(ESC, FORM)
        # Only query uint32_t, so none of the types below are reached from a port.
        keys = END + "dq" + edit("count") + F2 + HOME + DOWN * 3
        previous = ""
        for header, diagnostic in [
            ("STRUCT(A) { Missing x; };", "Unsupported type: Missing"),
            ("STRUCT(A) { bool x[0]; };", "Invalid array dimension in A.x"),
            ("STRUCT(A) { B x; }; STRUCT(B) { bool y; };", "Unsupported type: B"),
        ]:
            send(keys + "\n" + "\x7f" * len(previous) + header + F2 + F2, ERROR, diagnostic)
            send(ESC, FORM, "QUERY count")
            assert not any(work.iterdir())
            previous = header
            keys = ""
        valid = "STRUCT(B) { bool y; }; STRUCT(A) { B x; };"
        send("\n" + "\x7f" * len(previous) + valid + F2 + F2, PREVIEW)
        send(F2)
    assert (work / "Test/header.uh").read_text() == valid
    assert (work / "Test/interface.vul").read_text() == "QUERY(count, uint32_t);\n"
    print("A03 invalid fields and unused header types rejected, draft corrected and saved")


def protection(cli, work):
    existing = work / "existing"
    existing.mkdir()
    (existing / "keep").write_text("untouched")
    (work / "link").symlink_to("existing")
    (work / "dangling").symlink_to("absent")
    before = set(work.rglob("*"))
    for target, diagnostic in [("existing", "already exists"), ("link", "already exists"),
                               ("dangling", "already exists"), ("missing/pkg", "missing"),
                               ("partial", f"Errno {errno.EFBIG}"), ("cancel", None)]:
        with terminal(work, cli, "new", "Test", "-o", target, "--interactive") as (send, pid):
            send("", FORM)
            send("q" + edit("count") + F2 + F2, PREVIEW)
            if target == "partial":
                # Fail a real file write after validation, even under root.
                resource.prlimit(pid, resource.RLIMIT_FSIZE, (64, 64))
            if diagnostic:
                send(F2, ERROR, diagnostic)
            send(ESC, FORM)
            send(ESC)
        assert set(work.rglob("*")) == before, target
        assert (existing / "keep").read_text() == "untouched"
        assert os.readlink(work / "link") == "existing" and os.readlink(work / "dangling") == "absent"
    print("A03 existing and linked targets, missing parent, partial write and cancellation passed")


def entrypoints(directory, work):
    cli = directory / "vulcomp"
    for option in ("-h", "--help"):
        assert "--interactive" in run(work, cli, "new", option).stdout
    run(work, cli, "new", "--interactive", error="interactive terminal")
    assert not any(work.iterdir())
    with terminal(work, cli, "new", "--interactive") as (send, _):
        send("", FORM, "Module name")
        send(ESC)
    assert not any(work.iterdir())
    print(f"A01 vulcomp new help, non-terminal diagnostic and wizard cancellation passed in {directory}")


def creation(cli, work):
    with terminal(work, cli, "new", "Test", "--interactive") as (send, _):
        send("", FORM)
        send("q" + edit("count") + F2 + F2, PREVIEW, "sim/Test.vul")
        assert not any(work.iterdir())
        send(F2)
    package = work / "Test"
    assert (package / "interface.vul").read_text() == "QUERY(count, uint32_t);\n"
    assert "QUERY_IMPL(count)" in (package / "sim/Test.vul").read_text()
    assert json.loads((package / STATE).read_bytes())["format_version"] == 2
    print(f"A01 interactive creation passed in {cli.parent}")


def check_directory(directory, *, smoke=False):
    cli = directory / "vulcomp"
    with tempfile.TemporaryDirectory(prefix="vul-wizard-") as tmp:
        work = Path(tmp)
        entrypoints(directory, work)
        if smoke:
            creation(cli, work)
        (work / "commands").mkdir()
        commands(cli, work / "commands")
    if not smoke:
        check_cases(directory)


def check_cases(directory):
    cli = directory / "vulcomp"
    print(f"Checking diagnostics and golden packages in {directory}")
    with tempfile.TemporaryDirectory(prefix="vul-wizard-") as tmp:
        work = Path(tmp)
        for case in (argument_errors, validation, protection, payloads, report_protection, write_diagnostics):
            subdir = work / case.__name__
            subdir.mkdir()
            case(cli, subdir)
        for mode in ("sim", "sim-rtl"):
            (work / mode).mkdir()
            golden(cli, work / mode, mode)


def wizard_inputs(directory):
    # Match component tools and their runtime resources, excluding unrelated
    # local files, Python caches, examples and documentation.
    patterns = ("vulcomp_*.py", "sdk/**/*.py", "config/**/*.json", "doc/component/*.schema.json",
                "vullib/**/*.h", "vullib/**/*.hpp", "vullib/**/*.cpp", "vullib/**/*.sv")
    files = {Path("vulcomp"), Path("vulcomp-core")}
    for pattern in patterns:
        files.update(path.relative_to(directory) for path in directory.glob(pattern))
    for name in sorted(files):
        path = directory / name
        if not path.is_file() or path.resolve() != path:
            raise AssertionError(f"Expected a regular staged file at {path}")
    return files


def check_lite(build):
    install = build / "install"
    files, installed = wizard_inputs(build), wizard_inputs(install)
    if files != installed:
        missing = [install / name for name in files - installed] + [build / name for name in installed - files]
        raise AssertionError(f"Wizard input lists differ, missing: {sorted(missing)}")
    for name in sorted(files):
        left, right = build / name, install / name
        if (left.stat().st_mode ^ right.stat().st_mode) & 0o111:
            raise AssertionError(f"Wizard executable bits differ: {left} and {right}")
        if not filecmp.cmp(left, right, shallow=False):
            raise AssertionError(f"Wizard file contents differ: {left} and {right}")
    print(f"Compared {len(files)} wizard inputs in {build} and {install}")
    for directory in (build, install):
        check_directory(directory, smoke=True)
    with tempfile.TemporaryDirectory(prefix="vul-wizard-install-") as tmp:
        copy = Path(tmp)
        for name in files:
            (copy / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(install / name, copy / name)
        check_cases(copy)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin-dir", type=Path, help="test just this build or installation directory")
    args = parser.parse_args()
    build = FIXTURES.parents[1] / "build"
    if args.bin_dir:
        check_directory(args.bin_dir.resolve())
    elif os.environ.get("VUL_REGRESSION_LEVEL") == "lite":
        check_lite(build)
    else:
        for directory in (build, build / "install"):
            check_directory(directory)


if __name__ == "__main__":
    main()
