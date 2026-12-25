"""P3. Isolated generator packages, exercising the same CLI as a package consumer."""

from concurrent.futures import ThreadPoolExecutor
import json
import shutil


def write_json(name, obj):
    name.write_text(json.dumps(obj, indent=2))


def project(ctx, name="Gauge", dynamic=False):
    pkg = ctx.tmp / "lib" / name
    pkg.mkdir(parents=True)
    public = "spec.vul"
    (pkg / public).write_text("PARAMETER(STEP, 2);\nQUERY(count, uint32_t);\n")
    if dynamic:
        public = {"parameters": [{"name": "STEP", "kind": "int", "default": 2}],
                  "describe": "gen.py"}
    script = """from vulcomp_sdk import describe, generate
@describe
def layout(spec):
    return "QUERY(count, uint32_t);"
@generate
def build(spec, module):
    module.emit_vul("QUERY(count, uint32_t) { return %d; }" % spec.value("STEP"))
"""
    (pkg / "gen.py").write_text(script)
    write_json(pkg / "manifest.json", {
        "format_version": 1, "module": name, "version": "1.0.0", "interface": public,
        "implementations": [{"id": "make", "kind": "generator", "backend": ["sim", "rtl"],
                             "source": "gen.py", "produces": ["vul"]}]})
    return pkg


def command(ctx, pkg, op="generate", out="out", trust=True):
    args = [ctx.root / "build/vulcomp", op, pkg.name, "-C", pkg.parent, "--json",
            "--cache", ctx.tmp / "cache"]
    if op == "generate":
        args.extend(["--backend", "sim", "-o", ctx.tmp / out])
    if trust:
        args.extend(["--trust", pkg.parent])
    return args


def consumer(ctx, decl, code=""):
    main = ctx.tmp / "Main.utb"
    main.write_text('TOP("Top.vul");\nSIMULATION() { sim_nextcycle(); }\n')
    (ctx.tmp / "Top.vul").write_text(decl + "\n" + code + "\n")
    return main


def A31(ctx):
    for name, dynamic in (("Dynamic", True), ("Static", False)):
        pkg = project(ctx, name, dynamic)
        info = json.loads(ctx.run(*command(ctx, pkg, "info", trust=False)))
        assert info["schema"][0]["name"] == "STEP"
        if dynamic:
            ctx.run(*command(ctx, pkg, "inspect", trust=False), error="E_GENERATOR")
        data = json.loads(ctx.run(*command(ctx, pkg, "inspect")))
        assert data["stats"]["describe_calls"] == int(dynamic), data
        assert data["stats"]["generate_calls"] == 0
        assert data["spec"]["queries"][0]["name"] == "count"
        by_digest = json.loads(ctx.run(*command(ctx, pkg, "inspect", trust=False),
                                       "--trust", "sha256:" + info["digest"]))
        assert by_digest["stats"]["describe_calls"] == 0
        assert by_digest["semantic_key"] == data["semantic_key"]
        args = command(ctx, pkg, out=name)
        assert json.loads(ctx.run(*args))["stats"]["generate_calls"] == 1
        assert any("return 2;" in f.read_text() for f in (ctx.tmp / name).rglob("*.vul"))
        main = consumer(ctx, f"CHILD_INSTANCE({name}, x);",
                        "USE_CHILD_QUERY(x, count, sample, uint32_t);\nTICK_IMPL() { (void)sample(); }")
        out = ctx.tmp / ("sim-" + name)
        ctx.run(ctx.root / "build/vulsimgen", "-m", main, "-C", pkg.parent,
                "-o", out, "--trust", pkg, "--cache", ctx.tmp / "cold-sim-cache")
        copies = list((out / "component-debug").rglob("*.src"))
        assert any("return 2;" in f.read_text() for f in copies)
        assert any("interfaces" in f.parts for f in copies) == dynamic

    pkg = ctx.root / "example-component/GeneratedCounter"
    for op in ("inspect", "generate"):
        args = command(ctx, pkg, op, out="generated-sv")
        if op == "generate":
            args[args.index("sim")] = "rtl"
        row = json.loads(ctx.run(*args, "--param", "LOOKAHEAD=3"))
        assert {q["name"] for q in row["spec"]["queries"]} == {"count", "ahead1", "ahead2", "ahead3"}
        assert row["stats"]["generate_calls"] == int(op == "generate")
    assert any("ahead3__query__" in f.read_text() for f in (ctx.tmp / "generated-sv").glob("*.sv"))


def A33(ctx):
    def parent(name, dep):
        pkg = project(ctx, name)
        manifest = pkg / "manifest.json"
        obj = json.loads(manifest.read_text())
        obj["dependencies"] = {"Next": {"module": dep, "version": "1.0.0"}}
        obj["implementations"] = [{"id": "native", "kind": "vul", "backend": ["sim", "rtl"],
                                   "source": "body.vul", "files": ["Entry.vul"]}]
        write_json(manifest, obj)
        (pkg / "body.vul").write_text("""
CHILD_INSTANCE(Next, item);
CHILD_INSTANCE(Entry, local);
USE_CHILD_QUERY(item, count, current, uint32_t);
USE_CHILD_QUERY(local, shift, inc, uint32_t);
QUERY(count, uint32_t) { return current() + inc(); }
""")
        (pkg / "Entry.vul").write_text("QUERY(shift, uint32_t) { return %d; }" %
                                       (3 if name == "Outer" else 5))
        return pkg

    main = consumer(ctx, "CHILD_INSTANCE(Outer, counter);", """
REQUEST(report, ARG(uint32_t) value);
USE_CHILD_QUERY(counter, count, current, uint32_t);
TICK_IMPL() { report(current()); }""")
    main.write_text('TOP("Top.vul");\nSERVICE(report, ARG(uint32_t) value) { printf("sum=%u\\n", value); }\n'
                    'SIMULATION() { sim_nextcycle(); }\n')
    pkg = parent("Outer", "Inner")
    other = parent("Inner", "Leaf")
    sim = ctx.tmp / "sim"
    args = [ctx.root / "build/vulsimgen", "-m", main, "-C", pkg.parent, "-o", sim,
            "--trust", pkg.parent, "--cache", ctx.tmp / "cache"]
    output = ctx.run(*args, error="E_DEPENDENCY")
    assert "Outer" in output and "Inner" in output and "Leaf" in output
    leaf = project(ctx, "Leaf")
    ctx.run(*args)
    assert "sum=10" in ctx.run("bash", sim / "run.sh")
    manifest = other / "manifest.json"
    obj = json.loads(manifest.read_text())
    edge = obj["dependencies"]["Next"]
    edge["version"] = "1.1.0"
    write_json(manifest, obj)
    ctx.run(*args, "-f", error="E_DEPENDENCY")
    edge.update(module="Outer", version="1.0.0")
    write_json(manifest, obj)
    ctx.run(*args, "-f", error="E_CYCLE")
    edge.update(module=leaf.name)
    obj["implementations"][0]["files"] = ["Next.vul"]
    write_json(manifest, obj)
    (other / "Next.vul").touch()
    ctx.run(*args, "-f", error="E_SYMBOL")
    # Even different top-level names must not introduce ambiguous SV helpers.
    for name in ("First", "Second"):
        sv = project(ctx, name)
        manifest = sv / "manifest.json"
        settings = json.loads(manifest.read_text())
        settings["implementations"] = [{"id": "sv", "kind": "sv", "backend": ["rtl"],
                                        "source": name + ".sv", "files": ["Helper.sv"]}]
        write_json(manifest, settings)
        (sv / (name + ".sv")).write_text(f"module {name}(input clk, rstn, "
                                         "output [31:0] count__query__); endmodule\n")
        (sv / "Helper.sv").write_text("module Shadowed; endmodule\n")
    main = consumer(ctx, "CHILD_INSTANCE(First, x);\nCHILD_INSTANCE(Second, y);")
    msg = ctx.run(ctx.root / "build/vulrtlgen", "-m", main, "-C", pkg.parent,
                  "-o", ctx.tmp / "rtl", error="E_SYMBOL")
    assert "Shadowed" in msg and "First" in msg and "Second" in msg


def A34(ctx):
    pkg = project(ctx)
    report = ctx.tmp / "stats.json"
    main = consumer(ctx, "CHILD_INSTANCE(Gauge, counters, dims=[1024]);")
    args = [ctx.root / "build/vulsimgen", "-m", main, "-C", pkg.parent, "--trust", pkg,
            "-o", ctx.tmp / "sim", "--cache", ctx.tmp / "cache", "--report", report, "-f"]
    for calls in (1, 0):
        ctx.run(*args)
        stats = json.loads(report.read_text())["stats"]
        assert stats["generate_calls"] == calls and stats["instances"] >= 1024, stats
        ctx.metrics["cold" if calls else "warm"] = stats
    consumer(ctx, "CHILD_INSTANCE(Gauge, counters, dims=[2], PARAM(STEP)=COORD(0));")
    ctx.run(*args)
    ctx.metrics["two_configurations"] = json.loads(report.read_text())["stats"]
    assert ctx.metrics["two_configurations"]["generate_calls"] == 2


def A35(ctx):
    pkg = project(ctx)
    def make(name, *extra):
        return json.loads(ctx.run(*command(ctx, pkg, out=name), *extra))["stats"]["generate_calls"]
    with ThreadPoolExecutor(max_workers=ctx.jobs) as pool:
        assert sorted(pool.map(make, ("one", "two"))) == [0, 1]
    def contents(name):
        files = ctx.tmp / name
        return {f.relative_to(files): f.read_bytes() for f in files.rglob("*") if f.is_file()}
    assert contents("one") == contents("two")
    assert make("same", "--param", "STEP=2") == 0
    # A relocated tool with identical SDK sources reuses the entry. Editing
    # just the VUL renderer must invalidate it, even for an unchanged facade.
    local = ctx.tmp / "local"
    (local / "sdk").mkdir(parents=True)
    core = shutil.copy2(ctx.root / "build/vulcomp-core", local)
    for source in (ctx.root / "build/sdk").glob("*.py"):
        shutil.copy2(source, local / "sdk")
    def relocated(out):
        result = ctx.run(core, "generate", pkg.name, "-c", pkg, "--trust", pkg,
                         "--backend", "sim", "--cache", ctx.tmp / "cache", "-o", ctx.tmp / out)
        return json.loads(result)["stats"]["generate_calls"]
    assert relocated("identical-sdk") == 0
    entry, = (ctx.tmp / "cache").rglob("result.json")
    entry.write_text("bad")
    assert make("repair") == 1
    with (local / "sdk/vulcomp_vul.py").open("a") as renderer:
        renderer.write("\n# renderer edited\n")
    assert relocated("updated-sdk") == 1
    assert relocated("warm-sdk") == 0
    script = pkg / "gen.py"
    script.write_text(script.read_text() + "\n# edited\n")
    assert make("newscript") == 1
    (pkg / "data.mem").write_text("01")
    assert make("data") == 1
    assert make("target", "--vendor", "acme") == 1
    dep = project(ctx, "Dep")
    manifest = pkg / "manifest.json"
    obj = json.loads(manifest.read_text())
    obj["dependencies"] = {"Other": {"module": dep.name, "version": "1.0.0"}}
    write_json(manifest, obj)
    assert make("withdep") == 1
    (dep / "data.mem").write_text("02")
    assert make("newdep") == 1
    spec = pkg / "spec.vul"
    spec.write_text("TYPE_PARAMETER(T, Int<37>);\n" + spec.read_text())
    assert make("type") == 1
    assert make("same_type", "--type", "T=Int<37>") == 0
    assert make("new_type", "--type", "T=Int<38>") == 1
    obj["cache"] = False
    write_json(manifest, obj)
    assert make("single") == make("repeat") == 1


def A36(ctx):
    pkg = project(ctx)
    marker = ctx.tmp / "marker"
    path = pkg / "gen.py"
    path.write_text(f"from pathlib import Path\nPath({str(marker)!r}).touch()\n")
    ctx.run(*command(ctx, pkg, trust=False), error="E_GENERATOR")
    assert not marker.exists()
    prologue = """import sys
from pathlib import Path
out = Path(sys.argv[sys.argv.index("--output")+1])
out.mkdir(exist_ok=True)
(out/"ok.vul").write_text("QUERY(count, uint32_t) { return 1; }")
result = out/"result.json"
"""
    args = command(ctx, pkg)
    for code in ("raise SystemExit(4)", "import time; time.sleep(5)", "result.write_text('bad')"):
        path.write_text(prologue + code)
        ctx.run(*args, "--timeout", "1", error="E_GENERATOR")
    for change in ({"entry": "../escape.vul"}, {"entry": "missing.vul"},
                   {"protocol_version": 2}, {"protocol_version": 1.0},
                   {"kind": "sv"}, {"spec": {"queries": []}}):
        obj = {"protocol_version": 1, "kind": "vul", "entry": "ok.vul", **change}
        path.write_text(prologue + f"result.write_text({json.dumps(obj)!r})")
        ctx.run(*args, error="E_GENERATOR")
    obj = {"protocol_version": 1, "kind": "vul", "entry": "ok.vul"}
    result = f"result.write_text({json.dumps(obj)!r})"
    path.write_text(prologue + "(out/'escape').symlink_to(out.parent)\n" + result)
    ctx.run(*args, error="E_GENERATOR")
    path.write_text(prologue + "(out/'ok.vul').write_text('QUERY(count, uint64_t) { return 0; }')\n"
                    + result)
    ctx.run(*args, error="E_INTERFACE")
    assert not list((ctx.tmp / "cache").rglob("result.json"))
    path.write_text(prologue + result)
    ctx.run(*args)
    ctx.run(*command(ctx, pkg, out="hot", trust=False), error="E_GENERATOR")

    # Validate the real toolchain pin ABI on parameterized SV, including a
    # one-element unpacked array (scalar and array of one are not interchangeable).
    (pkg / "spec.vul").write_text("PARAMETER(STEP, 2);\n"
                                  "SERVICE(write, dims=[1], ARG(uint32_t) value);\n"
                                  "QUERY(count, uint32_t);\n")
    settings = json.loads((pkg / "manifest.json").read_text())
    settings["implementations"] = [{
        "id": "manual", "backend": ["rtl"], "kind": "sv", "module": "Acc",
        "source": "acc.sv", "parameters": {"BITS": "STEP * 16"},
        "ports": {"clk": "clock", "write_value__": "data", "spare": "1'b0"}}]
    write_json(pkg / "manifest.json", settings)
    body = """module Acc #(parameter int BITS = 0) (
    input wire clock, rstn, spare,
    input wire write__vld__ [1],
    input wire [BITS-1:0] data [1],
    output wire [BITS-1:0] count__query__
); endmodule
"""
    source = pkg / "acc.sv"
    source.write_text(body)
    check = [*command(ctx, pkg, op="validate", trust=False), "--backend", "rtl"]
    ctx.run(*check)
    for before, after in (("count__query__", "wrong_name"),
                          ("output wire", "input wire"),
                          ("data [1]", "data"),
                          ("data [1]", "data [2]"),
                          ("spare,", "spare, unexpected,"),
                          ("[BITS-1:0] count", "[BITS:0] count")):
        source.write_text(body.replace(before, after))
        ctx.run(*check, error="E_INTERFACE")

    # Compile through the real adapter, including an array handshake and a
    # declared outgoing REQUEST. A broken provider must not reach the output.
    (pkg / "spec.vul").write_text("SERVICE(write, dims=[2,3], handshake=true, ARG(uint32_t) value);\n"
                                  "REQUEST(report, ARG(uint32_t) value);\nQUERY(count, uint32_t);\n")
    summary = {"calls": {"write": ["report"]}, "combinational": {}, "state": "committed"}
    settings["implementations"] = [{
        "id": "model", "backend": ["sim"], "kind": "cpp_model", "source": "model.hpp",
        "class": "GaugeModel", "dependencies": summary}]
    write_json(pkg / "manifest.json", settings)
    body = """template<class Spec> struct GaugeModel {
    void reset() {}
    void commit() {}
    uint32_t count() const { return 3; }
    bool write_ready(uint32_t, uint32_t) const { return true; }
    template<class Report> void write(uint32_t idx, uint32_t value, Report report) {
        report(value + idx);
    }
};
"""
    source = pkg / "model.hpp"
    source.write_text(body)
    ctx.run(*command(ctx, pkg, "validate", trust=False))
    for before, after in (("void commit()", "void finish()"),
                          ("count() const", "count()"),
                          ("write_ready(uint32_t, uint32_t)", "write_ready(uint32_t)"),
                          ("report(value + idx)", "report()")):
        source.write_text(body.replace(before, after))
        ctx.run(*command(ctx, pkg, out="bad-model", trust=False), error="E_INTERFACE")
        assert not (ctx.tmp / "bad-model").exists()

    settings["implementations"] = [{
        "id": "generated", "backend": ["sim"], "kind": "generator", "source": "gen.py",
        "produces": ["cpp_model"]}]
    write_json(pkg / "manifest.json", settings)
    cached = set((ctx.tmp / "cache").rglob("result.json"))
    for model, error in ((body.replace("void reset()", "void restart()"), "E_INTERFACE"), (body, None)):
        path.write_text("from vulcomp_sdk import generate\n@generate\ndef emit(spec, module):\n"
                        f"    module.emit_cpp_model({model!r}, 'GaugeModel', {summary!r})\n")
        ctx.run(*command(ctx, pkg, out="new-model"), error=error)
        if error:
            assert set((ctx.tmp / "cache").rglob("result.json")) == cached
            assert not (ctx.tmp / "new-model").exists()
        else:
            generated, = (ctx.tmp / "new-model").glob("*.hpp")
            assert generated.read_text() == body

    generated_cpp_variants(ctx)


def generated_cpp_variants(ctx):
    # Two artifacts reuse C++ names. Two instances use the same artifact.
    # The model, support header and helper TU all depend on the concrete STEP.
    pkg = project(ctx, "Adder")
    settings = json.loads((pkg / "manifest.json").read_text())
    settings["implementations"][0].update(backend=["sim"], produces=["cpp_model"])
    write_json(pkg / "manifest.json", settings)
    (pkg / "spec.vul").write_text("""PARAMETER(STEP, 2);
SERVICE(load, ARG(uint32_t) x);
REQUEST(report, ARG(uint32_t) x);
QUERY(count, uint32_t);
""")
    model = r"""#ifndef ADDER_MODEL_H
#define ADDER_MODEL_H
#include <deque>
#include "math.hpp"
template<class Spec> struct Model {
    static_assert(Spec::STEP == increment);
    static constexpr auto text = R"(
#include "this is a string"
)";
    static_assert(text[1] == '#');
    std::deque<uint32_t> state;
    void clear() { state.assign(2, 0); }
    void commit() { state.front() = state.back(); }
    template<class Report> void add(uint32_t x, Report report) {
        state.back() = offset(state.front() + x);
        report(state.back());
    }
    uint32_t observe() const { return state.front(); }
};
#endif
"""
    (pkg / "gen.py").write_text(f'''from vulcomp_sdk import generate
@generate
def build(spec, module):
    helper = "#pragma once\\n#include <cstdint>\\nconstexpr int increment = %d;\\n" % spec.value("STEP")
    helper += "uint32_t offset(uint32_t);\\n"
    impl = '#include "math.hpp"\\nuint32_t offset(uint32_t x) {{ return x + increment; }}\\n'
    module.emit_cpp_model({model!r}, "Model",
        {{"calls": {{"load": ["report"]}}, "combinational": {{}}, "state": "committed"}},
        methods={{"load": "add", "count": "observe", "reset": "clear"}},
        files={{"math.hpp": helper, "math.cpp": impl}})
''')
    top, test = [], ['TOP("Top.vul");']
    for name, step in (("a", ""), ("b", ", PARAM(STEP)=5"), ("c", ", PARAM(STEP)=2")):
        top.extend([f"CHILD_INSTANCE(Adder, {name}{step});",
                    f"SERVICE(start_{name}, ARG(uint32_t) x);",
                    f"REQUEST(done_{name}, ARG(uint32_t) x);",
                    f"CONNECT_S_CS(start_{name}, {name}, load);",
                    f"CONNECT_CR_R({name}, report, done_{name});",
                    f"USE_CHILD_QUERY({name}, count, read_{name}, uint32_t);",
                    f"QUERY(value_{name}, uint32_t) {{ return read_{name}(); }}"])
        test.extend([f"REQUEST(start_{name}, ARG(uint32_t) x);",
                     f'SERVICE(done_{name}, ARG(uint32_t) x) {{ printf("{name}=%u\\n",x); }}',
                     f"QUERY(value_{name}, uint32_t);"])
    (ctx.tmp / "Top.vul").write_text("\n".join(top) + "\n")
    main = ctx.tmp / "Main.utb"
    main.write_text("\n".join(test) + """
SIMULATION() {
    sim_reset();
    start_a(10); start_b(20); start_c(30);
    assert(!value_a() && !value_b() && !value_c());
    sim_nextcycle();
    assert(value_a()==12 && value_b()==25 && value_c()==32);
    start_b(1);
    sim_nextcycle();
    assert(value_a()==12 && value_b()==31 && value_c()==32);
}
""")
    report = ctx.tmp / "adder-report.json"
    for directory, calls in (("cold", 2), ("warm", 0)):
        out = ctx.tmp / directory
        ctx.run(ctx.root / "build/vulsimgen", "-m", main, "-c", pkg, "-o", out,
                "--trust", pkg, "--report", report, "--cache", ctx.tmp / "cache")
        assert json.loads(report.read_text())["stats"]["generate_calls"] == calls
    ctx.run(*command(ctx, pkg, "validate"), "--param", "STEP=5")
    assert "a=12\nb=25\nc=32\nb=31" in ctx.run("bash", out / "run.sh")
