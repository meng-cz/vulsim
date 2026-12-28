#!/usr/bin/env python3
"""Drive the real component wizard in a PTY and compare it with the C++ wizard's output."""
import argparse
from contextlib import contextmanager
import errno
import fcntl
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

FIXTURES = Path(__file__).resolve().with_name("component_wizard")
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
        for name, text in viewed:
            assert text.encode() == expected[name], name
        assert {name for name, text in viewed} == expected.keys()
        assert set(work.iterdir()) == {preview}
        send(F2)
    assert set(work.iterdir()) == {preview, dest}
    actual = snapshot(dest)
    assert actual.keys() == expected.keys(), actual.keys() ^ expected.keys()
    for name, data in expected.items():
        assert actual[name] == data, name
    print(f"A02 {mode} preview and package match all {len(expected)} legacy files")
    maintenance(cli, dest)
    maintenance(cli, shutil.copytree(source, work / "legacy"))
    print(f"A04 {mode} legacy and new stub checks, updates and conflicts passed")


def maintenance(cli, package):
    def stub(mode, error=None):
        proc = run(package.parent, cli, "stub", package, mode, "--json", error=error)
        return json.loads(proc.stdout)

    assert stub("--check")["status"] == "OK"
    interface = package / "interface.vul"
    sim = package / "sim/Bridge.vul"
    sim.write_text(sim.read_text().replace("return {};", "return 42;"))
    interface.write_text(interface.read_text() + "QUERY(extra, uint32_t);\n")
    before = snapshot(package)
    stub("--check", "E_STALE")
    assert "+QUERY_IMPL(extra)" in stub("--diff")["diff"]
    assert snapshot(package) == before
    assert stub("--update")["status"] == "OK"
    assert "return 42;" in sim.read_text() and "QUERY_IMPL(extra)" in sim.read_text()
    if "rtl/Bridge.sv" in before:
        assert "extra__query__" in (package / "rtl/Bridge.sv").read_text()
    assert stub("--check")["status"] == "OK"
    interface.write_text(interface.read_text().replace("QUERY(count, uint16_t);", ""))
    before = snapshot(package)
    assert str(sim) in stub("--diff")["conflicts"]
    stub("--update", "E_CONFLICT")
    assert snapshot(package) == before


def commands(cli, work):
    for flags in [("--template", "shared"), ("--single",), ("--param", "N=3"), ("--type", "T=bool"),
                  ("--backend", "sim"), ("--jobs", "1"), ("--report", "report"), ("--json",)]:
        proc = run(work, cli, "new", "Stage", "--interactive", *flags, error="--interactive")
        if "--json" in flags:
            assert json.loads(proc.stdout)["error"]["code"] == "E_ARG"
    run(work, cli, "list", "--interactive", error="--interactive")
    run(work, cli, "new", "Stage", "--interactive=true", "--report=report", error="--interactive")
    assert not any(work.iterdir())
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
    print("A01 argument conflicts, missing curses and non-interactive commands passed")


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
    cli, old = directory / "vulcomp", directory / "vul-comp-creater"
    assert old.read_bytes().startswith(b"#!") and os.access(old, os.X_OK), old
    assert "--interactive" in run(work, cli, "new", "--help").stdout
    for option in ("-h", "--help"):
        proc = run(work, old, option)
        assert "Usage: vul-comp-creater" in proc.stdout and "vulcomp new --interactive" in proc.stderr
    run(work, old, "Stage", error="Usage: vul-comp-creater")
    for command in [(cli, "new", "--interactive"), (old,)]:
        proc = run(work, *command, error="interactive terminal")
        with terminal(work, *command) as (send, _):
            output = send("", FORM, "Module name")
            if command[0] == old:
                assert "deprecated" in proc.stderr and b"vulcomp new --interactive" in output
            send(ESC)
        assert not any(work.iterdir())
    print(f"A01/A05 new and compatibility entry points passed in {directory}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin-dir", type=Path, help="test just this build or installation directory")
    args = parser.parse_args()
    directory = args.bin_dir.resolve() if args.bin_dir else FIXTURES.parents[1] / "build"
    cli = directory / "vulcomp"
    with tempfile.TemporaryDirectory(prefix="vul-wizard-") as tmp:
        work = Path(tmp)
        entrypoints(directory, work)
        if not args.bin_dir:
            entrypoints(directory / "install", work)
        for case in (commands, validation, protection):
            subdir = work / case.__name__
            subdir.mkdir()
            case(cli, subdir)
        for mode in ("sim", "sim-rtl"):
            (work / mode).mkdir()
            golden(cli, work / mode, mode)


if __name__ == "__main__":
    main()
