#!/usr/bin/env python3
"""Compile trace-enabled simulations and check VCD widths, values and instance paths."""
from pathlib import Path
import os
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SIMGEN = ROOT / "build/vulsimgen"
WIDTHS = (64, 65, 80, 128, 129)
RESET_LOW = 0x0123456789ABCDEF
UPDATE_LOW = 0x2468ACE013579BDF


def run(command, cwd=ROOT, stdin=""):
    result = subprocess.run(command, cwd=cwd, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=180, input=stdin)
    if result.returncode:
        raise RuntimeError(f"command failed ({result.returncode}): {command}\n{result.stdout}")
    return result.stdout


def read_vcd(path, timed=False):
    """Return declarations and known value changes; ignore the initial unknown values."""
    cycle = 0
    scopes, declarations, identifiers, changes = [], {}, {}, {}
    for line in path.read_text().splitlines():
        fields = line.split()
        if not fields:
            continue
        if line.startswith("#"):
            cycle = int(line[1:])
        elif fields[0] == "$scope":
            scopes.append(fields[2])
        elif fields[0] == "$upscope":
            scopes.pop()
        elif fields[0] == "$var":
            width, identifier, leaf = int(fields[2]), fields[3], fields[4]
            name = ".".join(scopes + [leaf])
            if name in declarations:
                raise RuntimeError(f"duplicate VCD declaration: {name}")
            declarations[name] = width
            identifiers[identifier] = name
            changes[name] = []
        elif line[0] in "01b":
            bits, identifier = (fields[0][1:], fields[1]) if line.startswith("b") else (line[0], line[1:])
            if set(bits) <= {"0", "1"}:
                name = identifiers[identifier]
                if len(bits) != declarations[name]:
                    raise RuntimeError(f"incorrect VCD bit count for {name}: {bits}")
                changes[name].append((cycle, int(bits, 2)) if timed else int(bits, 2))
    return declarations, changes


def check_vcd(path, expected):
    declarations, changes = read_vcd(path)
    # The writer places all API signal paths under its synthetic logic scope.
    expected = {f"logic.{name}": value for name, value in expected.items()}
    if declarations != {name: width for name, (width, _) in expected.items()}:
        raise RuntimeError(f"incorrect VCD paths/widths: {declarations}")
    for name, (_, values) in expected.items():
        if changes[name] != values:
            raise RuntimeError(f"incorrect VCD values for {name}: {changes[name]} != {values}")


def assignments(target, width, low, middle=False):
    code = f"{target}.template pick<64>(0) = {low}ULL;\n"
    code += f"{target}.template pick<1>({width - 1}) = 1;\n"
    if middle and width > 64:
        code += f"{target}.template pick<1>(64) = 1;\n"
    return code


def expected_values(width, coordinate=0):
    reset = (RESET_LOW + coordinate) | (1 << (width - 1))
    update = (UPDATE_LOW + coordinate) | (1 << (width - 1))
    if width > 64:
        update |= 1 << 64
    return [reset, update, 0, reset]


def generated_case(directory, name, matcher):
    case = directory / name
    case.mkdir()
    (case / "header.uh").write_text("#pragma once\n#include <defhelper.hpp>\n")
    top = '#include "header.uh"\n'
    for width in WIDTHS:
        top += f"REGISTER(value{width}, Int<{width}>) {{\n"
        top += assignments(f"value{width}", width, RESET_LOW) + "}\n"
    top += "CHILD_INSTANCE(Node, lanes, dims=[2], PARAM(ROLE)=COORD(0));\n"
    top += "USE_CHILD_SERVICE(lanes[*], write, write_lane);\n"
    top += "SERVICE(write, ARG(uint32_t) mode) {\n"
    for width in WIDTHS:
        top += f"Int<{width}> next{width}{{}};\nif (mode == 1) {{\n"
        top += assignments(f"next{width}", width, UPDATE_LOW, middle=True) + "}\n"
        top += f"value{width}.setnext(next{width});\n"
    top += "write_lane<0>(mode); write_lane<1>(mode);\n}\n"
    (case / "Top.vul").write_text(top)
    node = '#include "header.uh"\nINTERFACE() { PARAMETER(ROLE, 0); SERVICE(write, ARG(uint32_t) mode); }\n'
    node += "REGISTER(value, Int<80>) {\n"
    node += assignments("value", 80, RESET_LOW).replace(f"{RESET_LOW}ULL", f"({RESET_LOW}ULL + ROLE)") + "}\n"
    node += "SERVICE(write, ARG(uint32_t) mode) { Int<80> next{}; if (mode == 1) {\n"
    node += assignments("next", 80, UPDATE_LOW, middle=True).replace(f"{UPDATE_LOW}ULL", f"({UPDATE_LOW}ULL + ROLE)")
    node += "} value.setnext(next); }\n"
    (case / "Node.vul").write_text(node)
    (case / "Main.utb").write_text(
        '#include <defhelper.hpp>\n#include <run.hpp>\n'
        'TOP("./Top.vul");\nPROJECT(".");\n'
        'REQUEST(write, ARG(uint32_t) mode);\n'
        'SIMULATION() { sim_nextcycle(); write(1); sim_nextcycle(); '
        'write(2); sim_nextcycle(); sim_reset(); sim_nextcycle(); }\n'
    )
    out = case / "out"
    command = [str(SIMGEN), "-m", str(case / "Main.utb"), "-f", "-o", str(out)]
    if matcher:
        command += ["--trace", matcher]
    run(command)
    # Compile separately so a run.sh compilation failure cannot be hidden by its last command.
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    run(compiler + ["-std=c++20", "-O0", "main.cpp", "-I.", "-o", "simulation"], cwd=out)
    run([str(out / "simulation")], cwd=out)
    if matcher:
        expected = {f"top.value{width}": (width, expected_values(width)) for width in WIDTHS}
        for port in ("write", "write_lane[0]", "write_lane[1]"):
            expected[f"top.{port}.__call__"] = (1, [0, 1, 0])
            expected[f"top.{port}.mode"] = (32, [0, 1, 2, 0])
        coordinates = (1,) if name == "filtered" else (0, 1)
        expected.update({f"top.lanes[{i}].value": (80, expected_values(80, i)) for i in coordinates})
        check_vcd(out / "trace.vcd", expected)
    elif (out / "trace.vcd").exists():
        raise RuntimeError("tracing disabled but trace.vcd was produced")
    print(f"generator trace check PASS: {name}", flush=True)


RUNTIME_TEST = r'''
#include "VulTestMain.hpp"
#include <array>
#include <stdexcept>
#include <cstdlib>

void check(bool condition) {
    if (!condition) throw std::runtime_error("trace runtime validation failed");
}

template <typename Fn> void rejected(Fn fn, const char *message) {
    try { fn(); }
    catch (const std::runtime_error &error) {
        check(std::string(error.what()).find(message) != std::string::npos);
        return;
    }
    throw std::runtime_error("invalid trace value was accepted");
}

void VulTestMain::simulation() {
    if (std::getenv("VUL_TEST_EXIT")) {
        if (*std::getenv("VUL_TEST_EXIT") == '1') {
            auto id = trace_registe_signal("runtime.pulse", 1, true);
            trace_init("exit.vcd", UINT64_MAX, 1000);
            trace_record(id, 1);
            trace_commit();
        }
        sim_exit();
    }
    const auto vector_id = trace_registe_signal("runtime.vector", 65);
    const auto array_id = trace_registe_signal("runtime.array", 129);
    const auto narrow_id = trace_registe_signal("runtime.narrow", 8);
    trace_init("runtime.vcd", 1, 1);
    trace_record(vector_id, std::vector<uint64_t>{5, 1});
    trace_record(array_id, std::array<uint64_t, 3>{7, 9, 1});
    trace_record(narrow_id, std::vector<uint64_t>{17});
    trace_commit();
    // A temporary array must be consumed synchronously, with no retained span.
    trace_record(array_id, std::array<uint64_t, 3>{11, 13, 1});
    rejected([&] { trace_record(vector_id, std::array<uint64_t, 1>{5}); }, "Insufficient");
    rejected([&] { trace_record(vector_id, std::vector<uint64_t>{5, 2}); }, "exceeds declared width");
    rejected([&] { trace_record(vector_id, std::array<uint64_t, 3>{5, 1, 1}); }, "High words");
    rejected([&] { trace_record(narrow_id, std::vector<uint64_t>{0,1}); }, "High words");
    rejected([&] { trace_record(narrow_id, uint64_t(256)); }, "exceeds declared width");
    trace_commit();
    // Multiple writes restoring a wide value must not emit a change or timestamp.
    trace_record(array_id, std::array<uint64_t, 3>{0, 0, 0});
    trace_record(array_id, std::array<uint64_t, 3>{11, 13, 1});
    trace_commit();
}
'''


def runtime_case(directory):
    case = directory / "runtime"
    case.mkdir()
    # Compile the actual runtime entrypoint using a minimal harness instead of generated modules.
    (case / "VulTestMain.hpp").write_text(
        '#pragma once\n#include "vullib.h"\n'
        'struct VulTestMain { void simulation(); };\n'
    )
    source = case / "test.cpp"
    source.write_text(RUNTIME_TEST)
    executable = case / "simulation"
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    run(compiler + ["-std=c++20", "-I", str(case), "-I", str(ROOT / "vullib"),
                    str(ROOT / "vullib/runtime/main.cpp"), str(source), "-o", str(executable)])
    run([str(executable)], cwd=case)
    check_vcd(case / "runtime.vcd", {
        "runtime.vector": (65, [(1 << 64) | 5]),
        "runtime.array": (129, [(1 << 128) | (9 << 64) | 7, (1 << 128) | (13 << 64) | 11]),
        "runtime.narrow": (8, [17]),
    })
    if "#3\n" in (case / "runtime.vcd").read_text():
        raise AssertionError("unchanged wide signal emitted a timestamp")
    for enabled in ("0", "1"):
        result = subprocess.run([executable], cwd=case, env={**os.environ, "VUL_TEST_EXIT": enabled},
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
        if result.returncode != 1 or result.stdout:
            raise AssertionError((enabled, result.returncode, result.stdout))
    check_vcd(case / "exit.vcd", {"runtime.pulse": (1, [1])})
    if read_vcd(case / "exit.vcd", timed=True)[1]["logic.runtime.pulse"] != [((1 << 64) - 1, 1)]:
        raise AssertionError("incorrect maximum VCD timestamp")
    print("generator trace check PASS: runtime compatibility and invalid values", flush=True)


def simulate(case, name, flags, stdin="", release=False):
    out = case / name
    run([SIMGEN, "-m", case / "Main.utb", "-f", "-o", out, *flags])
    cxx = shlex.split(os.environ.get("CXX", "c++"))
    run([*cxx, "-std=c++20", "-O0", "-DNDEBUG" if release else "-UNDEBUG",
         "main.cpp", "-I.", "-o", "test"], cwd=out)
    return out, run([out / "test"], cwd=out, stdin=stdin)


def check_timeline(path, expected, start=1):
    widths, changes = read_vcd(path, timed=True)
    actual = {name.removeprefix("logic."): width for name, width in widths.items()}
    want = {name: width for name, (width, _) in expected.items()}
    if actual != want:
        raise AssertionError((actual, want))
    for name, (_, samples) in expected.items():
        events = [(start+i, value) for i, value in enumerate(samples) if not i or samples[i-1] != value]
        if changes["logic." + name] != events:
            raise AssertionError((name, changes["logic." + name], events))


def transaction_case(root, full):
    case = root / "transactions"
    case.mkdir()
    (case / "header.uh").write_text("""#pragma once
#include <defhelper.hpp>
STRUCT(Tag) { int8_t code; };
STRUCT(Packet) { Tag tag; Int<80> data; };
""")
    (case / "Top.vul").write_text("""
#include "header.uh"
REGISTER(last, int8_t) { last = -1; }
REGISTER(wide, int128_t) { wide = -3; }
REGISTER(bank, Tag, dims=[2]) { bank[0].code = 5; bank[1].code = -2; }
REQUEST(ask, handshake=true, ARG(Packet) item, RESP(Tag) answer);
SERVICE(step, ARG(Packet) input, RESP(uint8_t) output) {
    last.setnext(input.tag.code);
    bank.setnext(1, input.tag);
    Tag reply;
    reply.code = input.tag.code + 42;  // Combinational default, also visible on rejection.
    if (!ask(input, reply)) { output = 99; return; }
    output = static_cast<uint8_t>(reply.code);
}
""")
    (case / "Main.utb").write_text("""
#include <run.hpp>
#include "header.uh"
TOP("Top.vul");
PROJECT(".");
REQUEST(step, ARG(Packet) input, RESP(uint8_t) output);
SERVICE(ask, ready=(item.tag.code != 0), ARG(Packet) item, RESP(Tag) answer) {
    answer.code = item.tag.code + 2;
}
SIMULATION() {
    auto issue = [&](int8_t code) {
        Packet p{};
        p.tag.code = code;
        p.data.template pick<1>(79) = 1;
        p.data.template pick<8>(0) = static_cast<uint8_t>(code);
        uint8_t result = 0;
        step(p, result);
    };
    sim_nextcycle();
    issue(-2); sim_nextcycle();
    issue(0); sim_nextcycle();
    issue(3); sim_nextcycle();
    issue(3); sim_nextcycle();
    issue(9); sim_reset(); sim_nextcycle();
    issue(0); sim_nextcycle();
    sim_nextcycle();
}
""")
    codes = [0, 254, 0, 3, 3, 0, 0, 0]
    calls = [0, 1, 1, 1, 1, 0, 1, 0]
    data = [(1 << 79) + v if active else 0 for v, active in zip(codes, calls)]
    expected = {
        "top.last": (8, [255, 254, 0, 3, 3, 255, 0, 0]),
        "top.ask.__call__": (1, calls),
        "top.ask.__return__": (1, [0, 1, 0, 1, 1, 0, 0, 0]),
        "top.ask.item.tag.code": (8, codes),
        "top.ask.item.data": (80, data),
        "top.ask.answer.code": (8, [0, 0, 42, 5, 5, 0, 42, 0]),
        "top.step.__call__": (1, calls),
        "top.step.input.tag.code": (8, codes),
        "top.step.input.data": (80, data),
        "top.step.output": (8, [0, 0, 99, 5, 5, 0, 99, 0]),
    }
    out, _ = simulate(case, "smoke", ["--trace", "top.last,top.ask, top.step.*"])
    check_timeline(out / "trace.vcd", expected)
    print("generator trace PASS: register, request, service and idle pulses", flush=True)
    if not full:
        return
    expected["top.wide"] = (128, [(1 << 128) - 3]*8)
    expected["top.bank[0].code"] = (8, [5]*8)
    expected["top.bank[1].code"] = (8, [254, 254, 0, 3, 3, 254, 0, 0])
    rules = case / "trace.txt"
    rules.write_text("  # comment\n  top.bank[*].code // signed\n*.ask.*\ntop.step\n")
    out, _ = simulate(case, "release", ["-T", rules, "--trace", "top.last,top.wide,top.*.data"], release=True)
    check_timeline(out / "trace.vcd", expected)
    # Ensure a partial projection does not add implicit declarations.
    out, _ = simulate(case, "partial", ["--trace", "top.ask.*.code,top.bank[1].code,top.step.output"])
    check_timeline(out / "trace.vcd", {k: expected[k] for k in (
        "top.ask.answer.code", "top.ask.item.tag.code", "top.bank[1].code", "top.step.output")})
    print("generator trace PASS: files, overlap, release and field selection", flush=True)
    breaks = case / "breaks.txt"
    breaks.write_text(""" # Only idle cycles suppress response comparisons.
top.ask.answer.code == 0
top.ask.answer.code == 42
(top.ask.item.tag.code < 0) && (top.last == -2)
top.ask.__return__ == 0b0
top.ask.item.data >= 0x80000000000000000003 && top.ask.item.tag.code > 0
top.step.output != 0 && top.step.output <= 5
top.ask
""")
    out, log = simulate(case, "breaks", ["--trace", "*", "-B", breaks,
                            "--break", "top.step.__call__", "--breakcycles", "2"],
                        "c\nc\nc\nd\nwindow.vcd\nc\n")
    hits = [int(v) for v in re.findall(r"Hit at cycle (\d+)", log)]
    if hits != [2, 3, 4, 7] or (out / "trace.vcd").exists() or log.count("top.ask.answer.code == 0") != 1:
        raise AssertionError(log)
    for expr, count in [("top.ask.answer.code == 42", 2), ("top.ask.item.tag.code < 0", 1), ("top.ask.__return__ == 0b0", 2),
                        ("top.ask.item.data >=", 1), ("top.step.output != 0", 1),
                        ("top.step.__call__", 2)]:
        if log.count(expr) != count:
            raise AssertionError((expr, log))
    # Initial dumpvars is the state before cycles 6 and 7. Compare every
    # retained transition, including signals unchanged across the window.
    widths, changes = read_vcd(out / "window.vcd", timed=True)
    for key, (width, samples) in expected.items():
        want = [(0, samples[4])] + [(i+1, samples[i]) for i in (5, 6) if samples[i] != samples[i-1]]
        if widths["logic."+key] != width or changes["logic."+key] != want:
            raise AssertionError((key, changes["logic."+key], want))
    for flags, error in [
        (["--break", "top.ask"], "require tracing"),
        (["--trace", "top.ask", "--break", "top.step"], "not a traced signal"),
        (["--trace", "*", "--break", "top.*.__call__ == 1"], "wildcard"),
        (["--trace", "*", "--break", "top.ask.__return__ == 2"], "exceeds"),
        (["--trace", "*", "--break", "top.ask.item.tag.code == -129"], "exceeds"),
        (["--trace", "*", "--break", "top.ask.item.tag.code < 128"], "exceeds"),
        (["--trace", "*", "--break", "top.step.output == top.last"], "Invalid decimal"),
        (["--trace", "top.bank[2].code"], "matches no signals"),
        (["--trace", "top.ask[0]"], "matches no signals"),
        (["--trace", "top.bank[1]junk.code"], "Invalid trace path"),
    ]:
        result = subprocess.run([SIMGEN, "-m", case/"Main.utb", "-f", "-o", case/"bad", *flags],
                                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
        if not result.returncode or error not in result.stdout:
            raise AssertionError((flags, result.stdout))
    print("generator trace PASS: comparisons, rearming, history and diagnostics", flush=True)


def array_case(root):
    case = root / "ports"
    case.mkdir()
    (case / "header.uh").write_text("#pragma once\n#include <defhelper.hpp>\n")
    (case / "Top.vul").write_text("""
#include "header.uh"
SERVICE(push, dims=[2,2], handshake=true, ARG(uint16_t) x, RESP(uint16_t) y);
CHILD_INSTANCE(Lane, lanes, dims=[2,2]);
CONNECT_S_CS(push, lanes[*][*], load);
CHILD_INSTANCE(Slow, slow, clock_div=2);
""")
    (case / "Lane.vul").write_text("""
#include "header.uh"
REGISTER(saved, uint16_t);
SERVICE(load, handshake=true, ready=(x != 0), ARG(uint16_t) x, RESP(uint16_t) y) {
    saved.setnext(x);
    y = x + 1;
}
""")
    (case / "Slow.vul").write_text("""
#include "header.uh"
CHILD_INSTANCE(Lane, sink);
USE_CHILD_SERVICE(sink, load, feed);
TICK_IMPL() { uint16_t y = 0; feed(13, y); }
""")
    (case / "Main.utb").write_text("""
#include <run.hpp>
#include "header.uh"
TOP("Top.vul");
PROJECT(".");
REQUEST(push, dims=[2,2], handshake=true, ARG(uint16_t) x, RESP(uint16_t) y);
SIMULATION() {
    uint16_t y = 0;
    push<1,0>(7, y); push<0,0>(9, y); sim_nextcycle();
    y = 37;
    push<1,0>(0, y); push<1,1>(11, y); sim_nextcycle();
    sim_nextcycle();
    push<1,0>(12, y); sim_nextcycle();
    sim_reset(); sim_nextcycle();
}
""")
    # Both coordinates and the ancestor of an array must match exactly.
    rules = "top.push[*][0],top::lanes[1][0].load,top::lanes[1][*].saved,top::slow.feed,top::slow::*.load.y,top::slow::sink.saved"
    out, _ = simulate(case, "ports-out", ["--trace", rules])
    expected = {
        "top.lanes[1][0].saved": (16, [7,7,7,12,0]),
        "top.lanes[1][1].saved": (16, [0,11,11,11,0]),
        "top.slow.sink.saved": (16, [0,13,13,13,0]),
        "top.slow.sink.load.y": (16, [0,14,0,14,0]),
    }
    for prefix, calls, x in (
        ("top.push[1][0]", [1,1,0,1,0], [7,0,0,12,0]),
        ("top.push[0][0]", [1,0,0,0,0], [9,0,0,0,0]),
        ("top.lanes[1][0].load", [1,1,0,1,0], [7,0,0,12,0]),
        ("top.slow.feed", [0,1,0,1,0], [0,13,0,13,0]),
    ):
        expected[prefix+".__call__"] = (1, calls)
        expected[prefix+".__return__"] = (1, [int(v != 0) for v in x])
        expected[prefix+".x"] = (16, x)
        expected[prefix+".y"] = (16, [(v+1 if v else 37) if called else 0 for called, v in zip(calls, x)])
    check_timeline(out/"trace.vcd", expected)
    out, log = simulate(case, "break-out", ["--trace", "top::lanes[1][0].load.y,top.push[1][0].__return__",
                        "--break", "top::lanes[1][0].load.y == 37 && top.push[1][0].__return__ == 0"], "c\n")
    if re.findall(r"Hit at cycle (\d+)", log) != ["2"]:
        raise AssertionError(log)
    for rule in ("top::lanes[1].load", "top.push[0].x", "top.lanes[1][0].load", "top::*::slow.feed",
                 "top::lanes[0][2].saved", "top::slow::sink[0].load", "top.push[0][2]"):
        result = subprocess.run([SIMGEN, "-m", case/"Main.utb", "-f", "-o", case/"bad", "--trace", rule],
                                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
        if not result.returncode or "matches no signals" not in result.stdout:
            raise AssertionError((rule, result.stdout))
    print("generator trace PASS: indexed forwarding, shared instances and clock gaps", flush=True)


def component_case(root):
    # Compare the same response on both sides of a specialized C++ FIFO.
    out = root / "typed-fifo"
    main = ROOT / "example/component_v1/typed_fifo/Main.utb"
    run([SIMGEN, "-m", main, "-C", ROOT / "example-component", "-o", out,
         "--trace", "top::pending.cycle.item.tag.lane,top::pending.cycle.item.payload,top.offer.item.payload",
         "--break", "top::pending.cycle.item.tag.lane == 3 && top.offer.item.payload == 0x1000000003",
         "--breakcycles", "8"])
    log = run([out / "run.sh"], cwd=out, stdin="d\nwindow.vcd\nc\n")
    if re.findall(r"Hit at cycle (\d+)", log) != ["8"]:
        raise AssertionError(log)
    payload = (37, [0]*4 + [(1 << 36) + i for i in range(4)])
    check_timeline(out / "window.vcd", {
        "top.pending.cycle.item.tag.lane": (5, [0]*4 + list(range(4))),
        "top.pending.cycle.item.payload": payload,
        "top.offer.item.payload": payload,
    })
    print("generator trace PASS: typed FIFO response fields and breakpoint", flush=True)


def main():
    if not SIMGEN.is_file():
        raise RuntimeError(f"build vulsimgen first: {SIMGEN}")
    with tempfile.TemporaryDirectory(prefix="generator-trace-") as directory:
        directory = Path(directory)
        full = os.environ.get("VUL_REGRESSION_LEVEL", "full") == "full"
        transaction_case(directory, full)
        if full:
            array_case(directory)
            component_case(directory)
            generated_case(directory, "filtered", "top.*,top::lanes[1].value")
            generated_case(directory, "wildcard", "top.*,top::lanes[*].value")
            generated_case(directory, "disabled", None)
            runtime_case(directory)


if __name__ == "__main__":
    main()
