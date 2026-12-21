#!/usr/bin/env python3
"""Concrete array identities, coordinate binding, generated naming and diagnostics."""
import os
import re
from pathlib import Path
import subprocess
import tempfile

from tools.array_checks import check_definitions

LITE = os.environ.get("VUL_REGRESSION_LEVEL") == "lite"
ROOT = Path(__file__).resolve().parents[1]
SIMGEN = ROOT / "build/vulsimgen"
RTLGEN = ROOT / "build/vulrtlgen"


def run(command):
    return subprocess.run(command, cwd=ROOT, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


def case(name, modules, body="sim_nextcycle();", expected_error=None, check=None, rtl=False, rtl_check=None):
    with tempfile.TemporaryDirectory(prefix=f"array-{name}-") as directory:
        path = Path(directory)
        (path / "header.uh").write_text("#pragma once\n#include <defhelper.hpp>\n")
        for filename, text in modules.items():
            (path / filename).write_text('#include "header.uh"\n' + text)
        (path / "Main.utb").write_text(
            '#include <cstdlib>\n#include <defhelper.hpp>\n#include <run.hpp>\n'
            'TOP("./Top.vul");\nPROJECT(".");\nQUERY(result, uint32_t);\n'
            'SIMULATION() { ' + body + ' }\n'
        )
        # The nested query combines parameter arithmetic with a narrow register.
        # A width regression can pass generation and still change the result.
        simulate = not LITE or name in ("nested-structure", "partial-binding")
        result = run([str(SIMGEN), "-m", str(path / "Main.utb"), "-f", "-o", str(path / "out")])
        if expected_error:
            if result.returncode == 0 or expected_error not in result.stdout:
                raise RuntimeError(f"{name}: expected {expected_error!r}\n{result.stdout}")
        else:
            if result.returncode:
                raise RuntimeError(f"{name}: generation failed\n{result.stdout}")
            if check:
                check(path / "out", result.stdout)
            if simulate:
                simulated = run([str(path / "out/run.sh")])
                if simulated.returncode:
                    raise RuntimeError(f"{name}: simulation failed\n{simulated.stdout}")
        # Keep name sharing, nested parameterization and array scheduling in lite.
        if rtl and (not LITE or rtl_check or name in ("nested-structure", "array-priority-connected")):
            generated = run([str(RTLGEN), "-m", str(path / "Main.utb"), "-f", "-o", str(path / "rtl")])
            if generated.returncode:
                raise RuntimeError(f"{name}: RTL generation failed\n{generated.stdout}")
            if rtl_check:
                rtl_check(path / "rtl", generated.stdout)
            if simulate:
                simulated = run([str(path / "rtl/run.sh")])
                if simulated.returncode:
                    raise RuntimeError(f"{name}: RTL simulation failed\n{simulated.stdout}")
        print(f"generator array check PASS: {name}")


def names_check(out, log, rtl=False):
    expected = {"sim/top", "sim/top/arr1", "sim/top/arr1/fpu", "sim/top/arr2", "sim/top/arr2/fpu"}
    for suffix in ((".sv", ".logic.cpp") if rtl else (".decl.hpp", ".impl.hpp")):
        paths = {str(p.relative_to(out)).removesuffix(suffix) for p in (out / "sim").rglob("*" + suffix)}
        if paths != expected or "Total instances: 25" not in log:
            raise RuntimeError(f"incorrect generated identities: {paths}")
    for name, count in (("arr1", 8), ("arr2", 4)):
        check_definitions(out, f"PE_sim_top_{name}", [count], rtl=rtl)
        check_definitions(out, f"FPU_sim_top_{name}_fpu", [1], rtl=rtl)


def check_mesh(main, name, size):
    with tempfile.TemporaryDirectory(prefix="array-mesh-") as directory:
        for rtl in (False, True):
            out = Path(directory) / ("rtl" if rtl else "sim")
            flags = ["--trace", "top::mesh[1][1].datareg"] if not rtl and name == "DiagNode" else []
            generated = run([str(RTLGEN if rtl else SIMGEN), "-m", str(ROOT / main), "-f", "-o", str(out), *flags])
            if generated.returncode:
                raise RuntimeError(generated.stdout)
            check_definitions(out, f"{name}_sim_top_mesh", [size * size], rtl=rtl)
            # The full matrix workload is already run by the project regression.
            if name == "DiagNode" and (not rtl or not LITE):
                result = run([str(out / "run.sh")])
                if result.returncode or "systolic2d PASS" not in result.stdout:
                    raise RuntimeError(result.stdout)
                if not rtl:
                    trace = (out / "trace.vcd").read_text()
                    values = [int(bits, 2) for bits in re.findall(r"^b([01]+) ", trace, re.M)]
                    if trace.count("$var ") != 1 or "$scope module mesh[1][1] " not in trace or values != [2, 3, 4, 5]:
                        raise RuntimeError(f"wrong trace for shared mesh element: {trace}")
        print(f"generator array check PASS: {main} ({size * size} instances, one definition)")


check_mesh("example/systolic2d/Main.utb", "DiagNode", 2)
check_mesh("regression/array/Main.utb", "PE", 4)


case("five-names", {
    "Top.vul": '''CHILD_INSTANCE(PE, arr1, dims=[8]); CHILD_INSTANCE(PE, arr2, dims=[4]); QUERY(result, uint32_t) { return 0; }''',
    "PE.vul": "CHILD_INSTANCE(FPU, fpu);",
    "FPU.vul": "REGISTER(value, uint32_t);",
}, check=names_check, rtl=True, rtl_check=lambda out, log: names_check(out, log, rtl=True))

base = {"PE.vul": "INTERFACE() { PARAMETER(ROW, 3); PARAMETER(COL, 5); \n    QUERY(result, uint32_t);\n} QUERY(result, uint32_t) { return ROW*10+COL; }"}
for name, decl, error in [
    ("scalar-binding", "PARAM(ROW)=COORD(0)", "COORD dimension out of range"),
    ("out-of-range", "dims=[2], PARAM(ROW)=COORD(1)", "COORD dimension out of range"),
    ("duplicate-axis", "dims=[2], PARAM(ROW)=COORD(0), PARAM(COL)=COORD(0)", "Duplicate COORD binding"),
    ("duplicate-param", "dims=[2,2], PARAM(ROW)=COORD(0), PARAM(ROW)=COORD(1)", "specified more than once"),
    ("unknown-param", "dims=[2], PARAM(MISSING)=COORD(0)", "Unknown child PARAMETER"),
    ("override-after", "dims=[2], PARAM(ROW)=COORD(0), PARAM(ROW)=7", "specified more than once"),
    ("override-before", "dims=[2], PARAM(ROW)=7, PARAM(ROW)=COORD(0)", "specified more than once"),
]:
    case(name, dict(base, **{"Top.vul": f"CHILD_INSTANCE(PE, a, {decl}); QUERY(result, uint32_t) {{ return 0; }}"}), expected_error=error)

case("dimension-expression-binding", dict(base, **{"Top.vul": """
CHILD_INSTANCE(PE, a, dims=[2], PARAM( ROW )=COORD(clog2(2)-1));
USE_CHILD_QUERY(a[1], result, child_result, uint32_t);
QUERY(result, uint32_t) { return child_result(); }
"""}), body="if (result() != 15) std::exit(1); sim_nextcycle();", rtl=True)

case("partial-binding", dict(base, **{"Top.vul": '''
CHILD_INSTANCE(PE, a, dims=[2,3], PARAM(COL)=COORD(1));
USE_CHILD_QUERY(a[*][*], result, child_result, uint32_t);
QUERY(result, uint32_t) {
    auto v = child_result();
    return (v[0][0] == 30 && v[0][1] == 31 && v[0][2] == 32 &&
            v[1][0] == 30 && v[1][1] == 31 && v[1][2] == 32) ? 1 : 0;
}
'''}), body="if (result() != 1) std::exit(1); sim_nextcycle(); if (result() != 1) std::exit(2);",
     check=lambda out, log: check_definitions(out, "PE_sim_top_a", [2, 2, 2], rtl=False), rtl=True,
     rtl_check=lambda out, log: check_definitions(out, "PE_sim_top_a", [2, 2, 2], rtl=True))

case("explicit-shape-binding", dict(base, **{"Top.vul": '''
CHILD_INSTANCE(PE, a, dims=[1, 3], PARAM(COL)=COORD(1));
USE_CHILD_QUERY(a[0][2], result, child_result, uint32_t);
QUERY(result, uint32_t) { return child_result(); }
'''}), body="if (result() != 32) std::exit(1); sim_nextcycle();")

case("full-non-square-binding", dict(base, **{"Top.vul": '''
CHILD_INSTANCE(PE, a, dims=[2,3], PARAM(ROW)=COORD(0), PARAM(COL)=COORD(1));
USE_CHILD_QUERY(a[1][2], result, child_result, uint32_t);
QUERY(result, uint32_t) { return child_result(); }
'''}), body="if (result() != 12) std::exit(1); sim_nextcycle(); if (result() != 12) std::exit(2);", rtl=True)

case("nested-structure", {
    "Top.vul": '''CHILD_INSTANCE(PE, a, dims=[2], PARAM(ROW)=COORD(0));
USE_CHILD_QUERY(a[1], result, child_result, uint32_t);
QUERY(result, uint32_t) { return child_result(); }''',
    "PE.vul": '''INTERFACE() { PARAMETER(ROW, 9);
    QUERY(result, uint32_t);
}
CHILD_INSTANCE(FPU, fpu, dims=[ROW+1], PARAM(TAG)=ROW+7);
USE_CHILD_QUERY(fpu[ROW], result, child_result, uint32_t);
QUERY(result, uint32_t) { return child_result(); }''',
    "FPU.vul": '''INTERFACE() { PARAMETER(TAG, 2); PARAMETER(NEXT, TAG+1);
    QUERY(result, uint32_t);
}
REGISTER(value, Int<NEXT>) { value = TAG; }
QUERY(result, uint32_t) { return value.get().to<uint32_t>() + NEXT*100; }''',
}, body="if (result() != 908) std::exit(1); sim_nextcycle(); if (result() != 908) std::exit(2);", rtl=True)

# Both expressions select the next element. Parsing only the initial
# decimal offset would skip a node or reject a named constant.
case("registered-chain", {
    "Top.vul": '''CONFIG(STEP, 1);
CHILD_INSTANCE(Node, lane, dims=[3]);
CONNECT_CR_CS(lane[$], send, lane[$+2-1], receive);
CONNECT_CR_S(lane[2], send, finish);
CONNECT_CR_CS(lane[$], back, lane[$-STEP], reflect);
CONNECT_CR_S(lane[0], back, finish_back);
REGISTER(last, uint32_t);
REGISTER(first, uint32_t);
SERVICE(finish, ARG(uint32_t) value) { last.setnext(value); }
SERVICE(finish_back, ARG(uint32_t) value) { first.setnext(value); }
QUERY(result, uint32_t) { return first.get()*10 + last.get(); }''',
    "Node.vul": '''REQUEST(send, ARG(uint32_t) value);
REQUEST(back, ARG(uint32_t) value);
REGISTER(forward, uint32_t);
REGISTER(reverse, uint32_t);
SERVICE(receive, ARG(uint32_t) data) { forward.setnext(data); }
SERVICE(reflect, ARG(uint32_t) data) { reverse.setnext(data); }
TICK_IMPL() { send(forward.get()+1); back(reverse.get()+2); }''',
}, body="for (int i=1; i<=3; ++i) { sim_nextcycle(); if (result() != 21*i) std::exit(1); }", rtl=True)

# The first element also sends to a tap. A broadcast must not suppress its
# ordinary ring neighbor or synthesize another copy of the wrapper.
case("ring-broadcast", {
    "Top.vul": '''CHILD_INSTANCE(Node, lane, dims=[4]);
CONNECT_CR_CS(lane[$], send, lane[($+1)%4], receive);
CONNECT_CR_S(lane[0], send, tap);
REGISTER(tapped, uint32_t);
SERVICE(tap, ARG(uint32_t) x) { tapped.setnext(x); }
USE_CHILD_SERVICE(lane[*], seed, seed_all, ARG(uint32_t) x);
USE_CHILD_QUERY(lane[*], result, values, uint32_t);
TICK_IMPL() {
    std::array<uint32_t, 4> data{1, 2, 3, 4};
    seed_all(data);
}
QUERY(result, uint32_t) {
    auto v = values();
    return tapped.get()*10000 + v[0]*1000 + v[1]*100 + v[2]*10 + v[3];
}''',
    "Node.vul": '''REQUEST(send, ARG(uint32_t) x);
REGISTER(source, uint32_t);
REGISTER(sink, uint32_t);
SERVICE(seed, ARG(uint32_t) x) { source.setnext(x); }
SERVICE(receive, ARG(uint32_t) x) { sink.setnext(x); }
TICK_IMPL() { send(source.get()); }
QUERY(result, uint32_t) { return sink.get(); }''',
}, body="sim_nextcycle(); sim_nextcycle(); if (result() != 14123) std::exit(1);", rtl=True)

case("true-array-cycle", {
    "Top.vul": '''CHILD_INSTANCE(Node, lane, dims=[2]);
CONNECT_CR_CS(lane[$], send, lane[1-$], receive);
USE_CHILD_SERVICE(lane[0], receive, enter);
TICK_IMPL() { enter(); } QUERY(result, uint32_t) { return 0; }''',
    "Node.vul": "REQUEST(send); SERVICE(receive) { send(); }",
}, expected_error="Cyclic call")

case("array-multiple-sources", {
    "Top.vul": '''CHILD_INSTANCE(Node, lane, dims=[2]); CHILD_INSTANCE(Sink, sink);
CONNECT_CR_CS(lane[$], send, sink, receive); QUERY(result, uint32_t) { return 0; }''',
    "Node.vul": "REQUEST(send); TICK_IMPL() { send(); }",
    "Sink.vul": "SERVICE(receive) { }",
}, expected_error="called by multiple instances")

case("array-priority", {
    "Top.vul": '''WIRE(value, uint32_t) { value = 0; } REGISTER(saved, uint32_t);
CHILD_INSTANCE(Node, lane, dims=[2], PARAM(ROLE)=COORD(0));
CONNECT_CR_S(lane[1], high, high); CONNECT_CR_S(lane[0], low, low);
SERVICE(high, priority=20) { value = 7; }
SERVICE(low, priority=-20) { saved.setnext(value); }
TICK_IMPL() { value = value+10; }
QUERY(result, uint32_t) { return saved.get(); }''',
    "Node.vul": '''INTERFACE() { PARAMETER(ROLE, 0); REQUEST(high); REQUEST(low); }
TICK_IMPL() { if constexpr (ROLE == 1) high(); else low(); }''',
}, expected_error="is not connected")
# Each declared request still needs a connection, even when its call is statically inactive.
case("array-priority-connected", {
    "Top.vul": '''WIRE(value, uint32_t) { value = 0; } REGISTER(saved, uint32_t);
CHILD_INSTANCE(Node, lane, dims=[2], PARAM(ROLE)=COORD(0));
CONNECT_CR_S(lane[*], high, high); CONNECT_CR_S(lane[*], low, low);
SERVICE(high, dims=[2], priority=20) { value = 7; }
SERVICE(low, dims=[2], priority=-20) { saved.setnext(value); }
TICK_IMPL() { value = value+10; }
QUERY(result, uint32_t) { return saved.get(); }''',
    "Node.vul": '''INTERFACE() { PARAMETER(ROLE, 0); REQUEST(high); REQUEST(low); }
TICK_IMPL() { if constexpr (ROLE == 1) high(); else low(); }''',
}, body="sim_nextcycle(); if (result() != 17) std::exit(1);", rtl=True)

case("no-user-parameter-leak", {
    "Top.vul": "CHILD_INSTANCE(PE, a, dims=[2], PARAM(ROW)=COORD(0)); USE_CHILD_QUERY(a[1], result, child, uint32_t); QUERY(result, uint32_t) { return child(); }",
    "PE.vul": "INTERFACE() { PARAMETER(ROW, 0); \n    QUERY(result, uint32_t);\n} CHILD_INSTANCE(FPU, fpu); USE_CHILD_QUERY(fpu, result, child, uint32_t); QUERY(result, uint32_t) { return child(); }",
    "FPU.vul": "INTERFACE() { PARAMETER(ROW, 99); \n    QUERY(result, uint32_t);\n} QUERY(result, uint32_t) { return ROW; }",
}, body="if (result() != 99) std::exit(1); sim_nextcycle();", rtl=True,
   check=lambda out, log: check_definitions(out, "FPU_sim_top_a_fpu", [2], rtl=False),
   rtl_check=lambda out, log: check_definitions(out, "FPU_sim_top_a_fpu", [2], rtl=True))

case("shared-child-callback", {
    "Top.vul": '''CHILD_INSTANCE(PE, lane, dims=[2], PARAM(ROW)=COORD(0));
USE_CHILD_QUERY(lane[*], result, results, uint32_t);
QUERY(result, uint32_t) { auto v = results(); return v[0] * 100 + v[1]; }''',
    "PE.vul": '''INTERFACE() { PARAMETER(ROW, 0); QUERY(result, uint32_t); SERVICE(lookup, dims=[2], RESP(uint32_t) value); }
CHILD_INSTANCE(Worker, worker);
CONNECT_CR_S(worker, read, lookup);
SERVICE(lookup, dims=[2], RESP(uint32_t) value) { value = 10 * ROW + IDX + 1; }
USE_CHILD_QUERY(worker, result, child, uint32_t);
QUERY(result, uint32_t) { return child(); }''',
    "Worker.vul": '''REQUEST(read, dims=[2], RESP(uint32_t) value);
PIPELINE(fetch, latency=2, REQUEST(read, 1), OREG(saved, uint32_t)) {
    uint32_t a = 0, b = 0;
    read<0>(a);
    read<1>(b);
    saved = a + b;
}
QUERY(result, uint32_t) { return saved; }''',
}, body="for (int i=0; i<8; ++i) sim_nextcycle(); if (result() != 323) std::exit(1);",
   check=lambda out, log: check_definitions(out, "Worker_sim_top_lane_worker", [2], rtl=False), rtl=True,
   rtl_check=lambda out, log: check_definitions(out, "Worker_sim_top_lane_worker", [2], rtl=True))

case("internal-coordinate-reference", {
    "Top.vul": "CHILD_INSTANCE(PE, a, dims=[2]); QUERY(result, uint32_t) { return 0; }",
    "PE.vul": "QUERY(result, uint32_t) { return __vul_idx_0; }",
}, expected_error="not a user API")

case("coordinate-dependent-query-width", {
    "Top.vul": "CHILD_INSTANCE(PE, a, dims=[2], PARAM(ROW)=COORD(0)); USE_CHILD_QUERY(a[1], result, child, uint32_t); QUERY(result, uint32_t) { return child(); }",
    "PE.vul": "INTERFACE() { PARAMETER(ROW, 0); \n    QUERY(result, uint32_t);\n} CHILD_INSTANCE(FPU, fpu, PARAM(WIDTH)=ROW+1); USE_CHILD_QUERY(fpu, result, child, Int<ROW+1>); QUERY(result, uint32_t) { return child().to<uint32_t>(); }",
    "FPU.vul": "INTERFACE() { PARAMETER(WIDTH, 9); \n    QUERY(result, Int<WIDTH>);\n} REGISTER(value, Int<WIDTH>) { value = 1; } QUERY(result, Int<WIDTH>) { return value.get(); }",
}, body="if (result() != 1) std::exit(1); sim_nextcycle(); if (result() != 1) std::exit(2);", rtl=True)

case("comparison-in-call-index", {
    "Top.vul": "REGISTER(saved, uint32_t); CHILD_INSTANCE(Node, n, PARAM(ROLE)=1); CONNECT_CR_S(n, send, capture); SERVICE(capture, dims=[2], ARG(uint32_t) data) { if constexpr (IDX == 1) { saved.setnext(data); } } QUERY(result, uint32_t) { return saved.get(); }",
    "Node.vul": "INTERFACE() { PARAMETER(ROLE, 0); REQUEST(send, dims=[2], ARG(uint32_t) data); } TICK_IMPL() { send<((ROLE > 0) ? 1 : 0)>(9); }",
}, body="sim_nextcycle(); if (result() != 9) std::exit(1);", rtl=True)

case("concrete-name-collision", {
    "Top.vul": "CHILD_INSTANCE(PE, arr, dims=[2], PARAM(ROW)=COORD(0)); CHILD_INSTANCE(PE, arr__0, PARAM(ROW)=7); CHILD_INSTANCE(PE, arr__v1, PARAM(ROW)=4); USE_CHILD_QUERY(arr[0], result, first, uint32_t); USE_CHILD_QUERY(arr__0, result, second, uint32_t); USE_CHILD_QUERY(arr[1], result, third, uint32_t); USE_CHILD_QUERY(arr__v1, result, fourth, uint32_t); QUERY(result, uint32_t) { return first()+second()*100 + third()*10 + fourth()*1000; }",
    "PE.vul": "INTERFACE() { PARAMETER(ROW, 3); \n    QUERY(result, uint32_t);\n} REGISTER(value, uint32_t) { value = ROW+1; } QUERY(result, uint32_t) { return value.get(); }",
}, body="if (result() != 5821) std::exit(1); sim_nextcycle(); if (result() != 5821) std::exit(2);", rtl=True)

# Both array declarations used to produce the physical name
# __vul_instance_arr__0__0. A lookup by that name silently chose one PE.
case("mixed-rank-names", {
    "Top.vul": """CHILD_INSTANCE(PE, arr, dims=[1, 1], PARAM(VALUE)=2);
CHILD_INSTANCE(PE, arr__0, dims=[1], PARAM(VALUE)=3);
USE_CHILD_QUERY(arr[0][0], result, first, uint32_t);
USE_CHILD_QUERY(arr__0[0], result, second, uint32_t);
QUERY(result, uint32_t) { return first()*10 + second(); }""",
    "PE.vul": """INTERFACE() {
    PARAMETER(VALUE, 0);
    QUERY(result, uint32_t);
}
REGISTER(value, uint32_t) { value = VALUE; }
QUERY(result, uint32_t) { return value.get(); }""",
}, body="if (result() != 23) std::exit(1);", rtl=True)

case("ignore-constexpr-in-literal", {
    "Top.vul": 'QUERY(result, uint32_t) { return 0; } TICK_IMPL() { const char* text = "if constexpr (unknown) call();"; }',
})

case("query-alias-later-coordinate-mismatch", {
    "Top.vul": "CHILD_INSTANCE(PE, arr, dims=[2], PARAM(ROW)=COORD(0)); USE_CHILD_QUERY(arr[*], result, child, Int<1>); QUERY(result, uint32_t) { return child()[0].to<uint32_t>(); }",
    "PE.vul": "INTERFACE() { PARAMETER(ROW, 0); \n    QUERY(result, Int<ROW+1>);\n} QUERY(result, Int<ROW+1>) { return 0; }",
}, expected_error="USE_CHILD_QUERY return type mismatch")

case("service-alias-later-coordinate-mismatch", {
    "Top.vul": "CHILD_INSTANCE(PE, arr, dims=[2], PARAM(ROW)=COORD(0)); USE_CHILD_SERVICE(arr[*], load, child); QUERY(result, uint32_t) { return 0; }",
    "PE.vul": "INTERFACE() { PARAMETER(ROW, 0); SERVICE(load, ARG(Int<ROW+1>) value); } SERVICE(load, ARG(Int<ROW+1>) value) { }",
}, expected_error="USE_CHILD_SERVICE signature mismatch")
