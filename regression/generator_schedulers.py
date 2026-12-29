"""Declaration errors and compile-time port bounds for PRIORITYQUEUE, PRIORITYMAP and IDPOOL."""
from pathlib import Path
import subprocess
import tempfile

from tools.cxx import compiler, verilator_env

ROOT = Path(__file__).resolve().parents[1]
INVALID = [
    ("PRIORITYQUEUE(q, uint32_t, 0)", "depth"),
    ("PRIORITYQUEUE(q, uint32_t, 1, priority_bits=33)", "priority_bits"),
    ("PRIORITYQUEUE(q, uint32_t, 1, priority_bits=0)", "priority_bits"),
    ("PRIORITYQUEUE(q, uint32_t, 1, write_ports=-1)", "write_ports"),
    ("PRIORITYQUEUE(q, uint32_t, 1, read_ports=0)", "read_ports"),
    ("PRIORITYQUEUE(q, uint32_t, 1, order=fifo)", "order"),
    ("PRIORITYQUEUE(q, uint32_t, 1, mode=free_first)", "mode"),
    ("PRIORITYQUEUE(q, Tag, 4)", "KeyHash"),
    ("PRIORITYMAP(q, Tag, uint64_t, 4)", "KeyHash"),
    ("PRIORITYMAP(q, Tag, bool, 1, KeyHash(Tag, key))", "KeyHash"),
    ("PRIORITYQUEUE(q, Tag, 2, KeyHash(uint8_t, key.id;))", "single-line"),
    ("PRIORITYMAP(q, Tag, bool, 2, KeyHash(uint8_t, key.id +\n1))", "single-line"),
    ("PRIORITYQUEUE(q, Tag, 2, KeyHash(Int<3>, key.id), priority_bits=4)", "priority_bits"),
    ("PRIORITYQUEUE(q, uint8_t, 3, value=bool)", "unknown attribute"),
    ("PRIORITYMAP(q, uint8_t, bool, 2, read_ports=0)", "read_ports"),
    ("PRIORITYMAP(q, uint8_t, bool, 2, write_ports=0)", "write_ports"),
    ("IDPOOL(q, 0)", "size"),
    ("IDPOOL(q, 4, alloc_ports=2-2)", "alloc_ports"),
    ("IDPOOL(q, 4, free_ports=-1)", "free_ports"),
    ("IDPOOL(q, 4, policy=lru)", "policy"),
    ("IDPOOL(q, 4, mode=read_first)", "mode"),
    ("IDPOOL(q, 4, read_ports=1)", "unknown attribute"),
    ("IDPOOL(q, 4, free_ports=1, free_ports=2)", "more than once"),
]


def run(command, cwd=ROOT, env=None):
    return subprocess.run(command, cwd=cwd, env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


with tempfile.TemporaryDirectory(prefix="vul-schedulers-") as tmp:
    path = Path(tmp)
    (path / "header.uh").write_text("#pragma once\n")
    top = path / "Top.vul"
    main = path / "Main.utb"
    main.write_text('TOP("./Top.vul");\nPROJECT(".");\nSIMULATION() { sim_nextcycle(); }\n')
    out = path / "out"
    for tool in ["vulsimgen", "vulrtlgen"]:
        generate = [ROOT / "build" / tool, "-m", main, "-f", "-o", out]
        for declaration, expected in INVALID:
            top.write_text("STRUCT(Tag) { uint8_t id; };\n" + declaration + ";\n")
            result = run(generate)
            if not result.returncode or expected not in result.stdout:
                raise AssertionError(f"{tool}: {declaration}\n{result.stdout}")

        for call in ["q.popnext<2>()", "q.pushnext<1>(3)", "q.pushnext(3, 2)", "q.value()",
                     "m.pushnext(2)", "m.pushnext<1>(3, 2)", "m.key<1>()", "m.value<1>()",
                     "ids.allocnext<1>()", "ids.freenext<2>(0)"]:
            top.write_text("PRIORITYQUEUE(q, uint8_t, 5, read_ports=2);\nIDPOOL(ids, 3, free_ports=2);\n"
                           "PRIORITYMAP(m, uint8_t, uint8_t, 5);\n"
                           f"TICK_IMPL() {{ {call}; }}\n")
            result = run(generate)
            if tool == "vulsimgen":
                result.check_returncode()
                result = run([compiler(), "-std=c++20", "-I.", "-fsyntax-only", "main.cpp"], out)
            method = call.split(".")[1].split("<")[0].split("(")[0]
            if not result.returncode or method not in result.stdout:
                raise AssertionError(f"{tool}: expected failure for {call}\n{result.stdout}")

    # Inspect elaborated widths, not just the names of generated parameters.
    top.write_text("""
STRUCT(Tag) { uint64_t id; uint8_t rank; };
PRIORITYQUEUE(raw, Int<72>, 5);
PRIORITYMAP(tiny, uint8_t, bool, 5);
PRIORITYMAP(wide, Tag, Int<128>, 5, KeyHash(uint8_t, key.rank));
MAP(cache, Tag, Int<128>, ways=2, KeyHash(uint8_t, key.rank));
SET(members, uint32_t, ways=2);
TICK_IMPL() {
    Tag item = {};
    raw.pushnext(Int<72>(1));
    tiny.pushnext(7, true);
    wide.pushnext(item, Int<128>(2));
    cache.writenext(item, Int<128>(3));
    members.writenext(4);
}
""")
    run([ROOT / "build/vulrtlgen", "-m", main, "-f", "-o", out]).check_returncode()
    sv = out / "sim/top.sv"
    checks = """
initial begin
    if (raw__inst.PayloadBits != 0 || raw__inst.PriorityBits != 72)
        $fatal(1, "identity key must be its own rank");
    if (tiny__inst.Indirect || tiny__inst.PayloadBits != 1)
        $fatal(1, "one-bit value should be inline");
    if (!wide__inst.Indirect || $bits(wide__inst.items[0]) != 11 ||
        $bits(wide__inst.payload[0]) != 200)
        $fatal(1, "wide payload should use an 8-bit rank and 3-bit slot");
    if (!cache__inst.UseTag || $bits(cache__inst.keys[0]) != 144 ||
        $bits(cache__inst.values[0]) != 256 || $bits(cache__inst.tags[0]) != 16)
        $fatal(1, "map must separate hash, exact key and value");
    if (members__inst.UseTag || members__inst.HasValue)
        $fatal(1, "plain SET needs no tag or value memory");
    $finish;
end
"""
    sv.write_text(sv.read_text().replace("endmodule", checks + "endmodule", 1))
    for command in (["verilator", "--binary", "-j", "1", "--top-module", "Top_sim_top",
                     "sim/top.sv", "priorityqueue.sv", "map.sv"], ["obj_dir/VTop_sim_top"]):
        result = run(command, out, env=verilator_env() if command[0] == "verilator" else None)
        if result.returncode:
            raise AssertionError(result.stdout[-4000:])
print("PRIORITYQUEUE, PRIORITYMAP and IDPOOL declaration and port diagnostics passed")
