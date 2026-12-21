#!/usr/bin/env python3
"""Check physical links in generated meshes and run their independent scoreboards."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from tools.array_checks import check_definitions

ROOT = Path(__file__).resolve().parents[1]
LITE = os.environ.get("VUL_REGRESSION_LEVEL") == "lite"


def run(command):
    result = subprocess.run(command, cwd=ROOT, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        raise RuntimeError(f"{command} failed\n{result.stdout[-4000:]}")
    return result.stdout


def links(rows, cols, wrap):
    """Enumerate each directed request and the service it must reach."""
    directions = [
        ("east", "from_left", 0, 1), ("west", "from_right", 0, -1),
        ("south", "from_above", 1, 0), ("north", "from_below", -1, 0),
        ("northwest", "direct", -1, -1),
        ("bend", "relay", 0, 1), ("forward", "finish", 1, 0),
    ] if wrap else [("right", "left", 0, 1), ("down", "up", 1, 0)]
    for i in range(rows):
        for j in range(cols):
            for request, service, di, dj in directions:
                r, c = i + di, j + dj
                if not wrap and (r >= rows or c >= cols):
                    continue
                yield i, j, request, r % rows, c % cols, service


def check_indexed_calls(out, top, pe, module, rows, cols, expected):
    name = f"{module}_sim_top_mesh"
    field = f"__vul_cells_{name}"
    impl = (out / "sim/top.impl.hpp").read_text()
    leaf = (out / "sim/top/mesh.impl.hpp").read_text()
    if top.count(f"std::array<{name}, {rows * cols}> {field};") != 1:
        raise RuntimeError("mesh must be a single contiguous object array")
    if any(token in top + impl + pe + leaf for token in
           ("std::function", "std::make_unique", "__instptr_", "__vul_request_")):
        raise RuntimeError("per-cell allocations or callback objects returned")
    for call in (f"{field}[i].__vul_bind(", f"{field}[i].on_current_tick()",
                 f"for (auto &cell : {field}) cell.apply_next_tick()",
                 f"for (auto &cell : {field}) cell.reset()"):
        if impl.count(call) != 1:
            raise RuntimeError(f"missing shared loop: {call}")

    # Verify each connection against the wrapper's runtime lookup, including
    # wrapping rows/columns, without assuming a wrapper per physical link.
    ports = {}
    for i, j, request, r, c, service in expected:
        ports.setdefault((request, service), {})[i * cols + j] = r * cols + c
    if top.count("__wrapper_") != len(ports):
        raise RuntimeError("expected one wrapper per request, independent of the number of cells")
    for (request, service), slots in ports.items():
        wrapper = f"__wrapper_{name}_{request}"
        if leaf.count(f"__parent->{wrapper}(__vul_slot") != 1:
            raise RuntimeError(f"{request} does not use its object's runtime index")
        rest = top.split(wrapper + "(size_t __vul_index,", 1)[1]
        body = re.split(r"\n(?:void|bool) __wrapper_|\n};", rest, maxsplit=1)[0]
        if module == "PE":
            offset = 1 if request == "right" else cols
            index = f"__vul_index + {offset}"
            edges = {int(i) for i in re.findall(r"case (\d+):", body)}
            if edges != set(range(rows * cols)) - slots.keys():
                raise RuntimeError(f"incorrect boundary exceptions for {request}")
        else:
            data = re.search(r"__vul_targets\[\] = \{([^}]+)\}", body)
            if not data or list(map(int, data[1].split(","))) != list(slots.values()):
                raise RuntimeError(f"incorrect destination indices for {request}")
            index = "__vul_targets[__vul_index]"
        if body.count(f"{field}[{index}].{service}(") != 1:
            raise RuntimeError(f"expected one indexed call to {service} in {wrapper}")


def check_rtl_links(top, expected):
    wires = set(re.findall(r"\bassign\s+(\w+)\s*=\s*(\w+)\s*;", top))
    for i, j, request, r, c, service in expected:
        source = f"__vul_instance_2d_mesh__{i}__{j}_{request}"
        dest = f"__vul_instance_2d_mesh__{r}__{c}_{service}"
        payload = "_value__" if service in ("up", "left") else "_x__"
        required = {(dest + suffix, source + suffix) for suffix in ("__vld__", payload)}
        if service in ("from_left", "relay", "finish"):
            required.add((source + "_y__", dest + "_y__"))
        if service == "from_left":
            required.add((source + "__rdy__", dest + "__rdy__"))
        if required - wires:
            raise RuntimeError(f"missing RTL connections: {required - wires}")


def check_mac(top, pe, rtl):
    if not rtl:
        for field in ("VulRegister<Token> a;", "VulRegister<Token> b;", "VulRegister<Int<32>> sum;"):
            if field not in pe:
                raise RuntimeError(f"missing PE register {field}")
        return
    # A token carries eight data bits, a first marker and a valid bit.
    for field in ("reg [9:0] a;", "reg [9:0] b;", "reg [31:0] sum;", "output [31:0] result__query__"):
        if field not in pe:
            raise RuntimeError(f"wrong PE storage or query width: {field}")
    for field in ("input [31:0] push_column__", "input [31:0] push_row__",
                  "output [511:0] snapshot__query__", "reg [107:0] skew;"):
        if field not in top:
            raise RuntimeError(f"wrong mesh interface or delay storage: {field}")
    # Ignore source locations in debug comments. Both emitters put the
    # product in a 16-bit temporary, then sign-extend it to the accumulator.
    logic = re.sub(r"//[^\n]*", "", pe)
    products = re.findall(r"(\w+)\s*=\s*[^;]*?\s\*\s[^;]*;", logic)
    if len(products) != 1 or not re.search(rf"\[15:0\]\s+{products[0]}\b", logic):
        raise RuntimeError(f"expected one 16-bit product in PE, got {products}")
    if re.search(r"\s\*\s", re.sub(r"//[^\n]*", "", top)):
        raise RuntimeError("unexpected multiplier outside PE")


def check_project(main, module, rows, cols, marker, backend, out):
    rtl = backend != "sim"
    tool = ROOT / "build" / ("vulrtlgen" if rtl else "vulsimgen")
    flags = ["--circt"] if backend == "circt" else []
    run([tool, *flags, "-m", ROOT / main, "-f", "-o", out])
    check_definitions(out, f"{module}_sim_top_mesh", [rows * cols], rtl=rtl)
    suffix = ".sv" if rtl else ".decl.hpp"
    top = (out / "sim" / ("top" + suffix)).read_text()
    pe = (out / "sim/top" / ("mesh" + suffix)).read_text()
    expected = list(links(rows, cols, wrap=module == "Node"))
    if rtl:
        check_rtl_links(top, expected)
    else:
        check_indexed_calls(out, top, pe, module, rows, cols, expected)
    if module == "PE":
        check_mac(top, pe, rtl)
    if not LITE:
        log = run([out / "run.sh"])
        if marker not in log:
            raise RuntimeError(f"missing {marker}\n{log}")
    print(f"PASS {main} {backend}: {rows * cols} instances, one definition, {len(expected)} links", flush=True)


with tempfile.TemporaryDirectory(prefix="vul-mesh-") as directory:
    # Doubling both dimensions must not create additional copies of the
    # two request wrappers. Keep the checked-in example unchanged.
    large = Path(directory) / "large"
    shutil.copytree(ROOT / "example/systolic_int8", large)
    header = large / "header.uh"
    header.write_text(header.read_text().replace("CONFIG(SIDE, 4)", "CONFIG(SIDE, 8)"))
    check_project(large / "Main.utb", "PE", 8, 8, "systolic_int8 PASS",
                  "sim", Path(directory) / "sim-large")
    backends = ["sim", "rtl"]
    if not LITE and os.environ.get("VUL_REGRESSION_CIRCT", "1") != "0":
        backends.append("circt")
    for backend in backends:
        check_project("example/systolic_int8/Main.utb", "PE", 4, 4, "systolic_int8 PASS",
                      backend, Path(directory) / f"int8-{backend}")
        if not LITE:
            check_project("regression/array/neighbors/Main.utb", "Node", 3, 4, "mesh_neighbors PASS",
                          backend, Path(directory) / f"neighbors-{backend}")
