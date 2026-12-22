"""Whole-project acceptance tests and CLI smoke tests."""
import json
import re
import shutil


def fixture(ctx):
    pkg = ctx.tmp / "Shared"
    pkg.mkdir()
    (pkg / "manifest.json").write_text(json.dumps({
        "module":"Shared", "version":"1.0.0", "format_version":1,
        "interface_headers":["public.uh"], "interface":"public.vul",
        "implementations":[{"id":"common", "backend":["sim","rtl"],
            "kind":"vul", "source":"impl.vul"}]}))
    (pkg / "public.uh").write_text("ALIAS(SharedWord, uint32_t);\n")
    (pkg / "public.vul").write_text("SERVICE(load, ARG(SharedWord) x);\nQUERY(value, SharedWord);\n")
    (pkg / "impl.vul").write_text("""
REGISTER(v, SharedWord);
SERVICE(load, ARG(SharedWord) x) { v.setnext(x); }
QUERY(value, SharedWord) { return v.get(); }
""")
    (ctx.tmp / "Top.vul").write_text("""
CHILD_INSTANCE(Shared, cells, dims=[2]);
USE_CHILD_SERVICE(cells[*], load, put, ARG(SharedWord) x);
USE_CHILD_QUERY(cells[*], value, get, SharedWord);
SERVICE(push) { put<0>(12); put<1>(37); }
QUERY(sum, uint32_t) { auto values = get(); return values[0] + values[1]; }
""")
    main = ctx.tmp / "Main.utb"
    main.write_text('TOP("Top.vul");\nREQUEST(push);\nQUERY(sum, uint32_t);\nSIMULATION() { push(); sim_nextcycle(); assert(sum()==49); }\n')
    return main, pkg


def A11(ctx):
    main, pkg = fixture(ctx)
    args = ["build/vulsimgen", "-m", main, "-c", pkg, "-o", ctx.tmp / "sim"]
    # A shallower file with the same basename must not leak into release RTL.
    manifest = pkg / "manifest.json"
    settings = json.loads(manifest.read_text())
    target = pkg / "small"
    target.mkdir()
    (pkg / "coeff.hex").write_text("ff\n")
    (target / "coeff.hex").write_text("2a\n")
    impl = target / "impl.vul"
    impl.write_text("ROM(coeff, 8, 2, init=coeff.hex);\n" + (pkg / "impl.vul").read_text())
    settings["implementations"][0].update(source="small/impl.vul", data=["small/coeff.hex"])
    manifest.write_text(json.dumps(settings))
    release = ctx.tmp / "release"
    ctx.run("build/vulrtlgen","--release","-t",main.with_name("Top.vul"),"-c",pkg,"-o",release)
    assert any("8'h2a" in f.read_text() for f in release.rglob("*.sv"))
    assert not (release / "component-debug").exists()
    impl.write_text(impl.read_text() + "CHILD_INSTANCE(Absent, bad);\n")
    ctx.run(*args, error="E_DEPENDENCY")
    (pkg / "public.uh").unlink()
    ctx.run(*args, error="E_DEPENDENCY")


def shared(ctx, run=False):
    main, pkg = fixture(ctx)
    signature = None
    for mode in ctx.backends:
        out = ctx.tmp / mode
        report = out / "report.json"
        ctx.run("build/vulsimgen" if mode == "sim" else "build/vulrtlgen",
                "-m", main, "-c", pkg, "-o", out, "--report", report,
                *(["--circt"] if mode == "circt" else []))
        rows = json.loads(report.read_text())["instances"]
        assert all(r["definition_id"] and r["spec_id"] for r in rows)
        assert len(rows) == 3 and rows[1]["definition_id"] == rows[2]["definition_id"]
        if signature is None:
            signature = rows[1]["spec"]
        assert rows[1]["spec"] == signature
        if run:
            ctx.run("bash", out / "run.sh")


def A12(ctx):
    shared(ctx)


def A13(ctx):
    shared(ctx, True)


def A14(ctx):
    import generator_components
    generator_components.test_private_variants(ctx.tmp)


def A15(ctx):
    import generator_components
    if ctx.lite:
        # B02 already exercises the complete legacy variant fixture.
        out = ctx.tmp / "shared-sv"
        ctx.run("build/vulrtlgen", "-m", generator_components.COUNTER_MAIN,
                "-c", generator_components.COUNTER, "-o", out)
    else:
        generator_components.test_variants(ctx.tmp)
        out = ctx.tmp / "variant-rtl"
    assert (out / "sim/top.sv").read_text().count("StepCounterActive #(") == 2
    assert (out / "components.f").read_text().count("rtl/Active.sv") == 1
    assert "if (mod_instance->component) continue" not in (ctx.root / "tools/vulrtlgen.cpp").read_text()


def check_tick_callbacks(ctx):
    # The SV implementation has no VUL tick body. Its call summary must
    # order TestMain callbacks even when declared in the opposite order.
    work = ctx.tmp / "tick"
    pkg = work / "Collector"
    pkg.mkdir(parents=True)
    (work / "header.uh").touch()
    (pkg / "header.uh").touch()
    (pkg / "manifest.json").write_text(json.dumps({
        "format_version": 1, "module": "Collector",
        "timing": {"dependencies": {"calls": {"tick": ["read_value", "write_value"]},
                                    "combinational": {"write_value": ["read_value"]}}},
        "simulation": {"source": "Collector.vul"},
        "rtl": {"source": "Collector.sv"}}))
    (pkg / "interface.vul").write_text("""REQUEST(read_value, RESP(uint32_t) data);
REQUEST(write_value, ARG(uint32_t) data);
""")
    (pkg / "Collector.vul").write_text("""TICK_IMPL() {
    uint32_t x = 0;
    read_value(x);
    if (x & 1U) write_value(x);
}
""")
    (pkg / "Collector.sv").write_text("""`timescale 1ns/1ps
module Collector(input logic clk, input logic rstn,
    output logic read_value__vld__, input logic [31:0] read_value_data__,
    output logic write_value__vld__, output logic [31:0] write_value_data__);
    assign read_value__vld__ = 1'b1;
    assign write_value__vld__ = read_value_data__[0];
    assign write_value_data__ = read_value_data__;
endmodule
""")
    (work / "Top.vul").write_text("""CHILD_INSTANCE(Collector, u);
REQUEST(read_value, RESP(uint32_t) data);
REQUEST(write_value, ARG(uint32_t) data);
CONNECT_CR_R(u, read_value, read_value);
CONNECT_CR_R(u, write_value, write_value);
SERVICE(ping, ARG(uint32_t) x, RESP(uint32_t) y) { y = x + 1U; }
""")
    main = work / "Main.utb"
    main.write_text("""TOP("Top.vul");
REQUEST(ping, ARG(uint32_t) x, RESP(uint32_t) y);
GLOBAL() { uint32_t calls = 0, cycle = 0; }
SERVICE(write_value, ARG(uint32_t) data) {
    assert(calls == 1U && data == cycle + 1U);
    calls |= 2U;
}
SERVICE(read_value, RESP(uint32_t) data) {
    assert(calls == 0);
    calls |= 1U;
    data = cycle + 1U;
}
SIMULATION() {
    sim_reset();
    assert(calls == 0);
    for (cycle = 0; cycle < 4; ++cycle) {
        calls = 0;
        uint32_t y = 0;
        ping(cycle, y);
        assert(y == cycle + 1U && calls == 0);
        sim_execute();
        assert(calls == ((cycle & 1U) ? 1U : 3U));
        sim_commit();
    }
}
""")
    for backend in ctx.backends:
        out = work / backend
        ctx.run("build/vulsimgen" if backend == "sim" else "build/vulrtlgen",
                "-m", main, "-c", pkg, "-o", out, *(["--circt"] if backend == "circt" else []))
        ctx.run("bash", out / "run.sh")


def A43(ctx):
    main, pkg = fixture(ctx)
    manifest = pkg / "manifest.json"
    settings = json.loads(manifest.read_text())
    impl = {"id":"fast", "kind":"cpp_model", "source":"model.hpp",
            "backend":["sim"], "class":"Counter"}
    settings["implementations"] = [impl]
    (pkg / "public.vul").write_text("SERVICE(load, ARG(uint32_t) x);\nREQUEST(send, ARG(uint32_t) x);\n")
    (pkg / "model.hpp").write_text("""#pragma once
template<class Spec> struct Counter {
    void reset() {}
    void commit() {}
    template<class Send> void load(uint32_t x, Send send) { send(x + 1); }
};
""")
    top = ctx.tmp / "Top.vul"
    top.write_text("""CHILD_INSTANCE(Shared, u);
SERVICE(start, ARG(uint32_t) x);
REQUEST(report, ARG(uint32_t) x);
CONNECT_S_CS(start, u, load);
CONNECT_CR_R(u, send, report);
""")
    main.write_text("""TOP("Top.vul");
REQUEST(start, ARG(uint32_t) x);
SERVICE(report, ARG(uint32_t) x) { printf("sent %u\\n",x); }
SIMULATION() { start(4); sim_nextcycle(); }
""")
    out = ctx.tmp / "sim"
    cmd = ["build/vulsimgen", "-m", main, "-c", pkg, "-o", out, "-f"]
    for summary in (None, {}, {"load":["hidden"]}, {"load":["send"]}):
        if summary is not None:
            impl["dependencies"] = {"state":"committed","calls":summary,"combinational":{}}
        manifest.write_text(json.dumps(settings))
        ctx.run(*cmd, error=None if summary == {"load":["send"]} else "E_TIMING")
    assert "sent 5" in ctx.run("bash", out / "run.sh")
    top.write_text("""CHILD_INSTANCE(Shared, a);
CHILD_INSTANCE(Shared, b);
CONNECT_CR_CS(a,send,b,load);
CONNECT_CR_CS(b,send,a,load);
""")
    log = ctx.run(*cmd, error="E_TIMING")
    assert "a.load" in log and "b.load" in log
    check_tick_callbacks(ctx)
    if not ctx.lite:
        import generator_components as old
        old.test_async_ports(ctx.tmp)


def A45(ctx):
    import generator_components as old
    package = ctx.tmp / "Relay"
    shutil.copytree(old.RELAY, package)
    out = ctx.tmp / "release"
    ctx.run("build/vulrtlgen", "-t", old.RELAY_MAIN.with_name("Top.vul"),
            "-c", package, "--release", "-o", out)
    package.rename(ctx.tmp / "moved")
    ctx.run("verilator","--lint-only","--top-module","Top_top","+incdir+components/OffsetRelay",
            *sorted(out.rglob("*.sv")), cwd=out)
    assert "VULCOMP_LOCK" in (out / "top.sv").read_text()
    if not ctx.lite:
        import generator_components_v1 as driver
        driver.benchmark(ctx)


def cli(ctx, *args, error=None):
    log = ctx.run(ctx.root / "build/vulcomp", *args, "--json", error=error)
    return json.loads(log)


def A51(ctx):
    main, pkg = fixture(ctx)
    library = ctx.tmp / "library"
    library.mkdir()
    cli(ctx,"pack",pkg,"-o",library / "Shared.vulcomp")
    pkg.rename(ctx.tmp / "unpacked")
    for backend in ("sim", "rtl"):
        out = ctx.tmp / backend
        ctx.run("build/vul"+backend+"gen","-m",main,"-C",library,"-o",out)
        assert "Shared" in (out / "components.lock.json").read_text()
        copy = out / "component-debug/components/Shared/impl.vul.src"
        assert copy.read_text() == (ctx.tmp / "unpacked/impl.vul").read_text()
        assert any(str(copy) in file.read_text() for file in out.rglob("*.dbgmap"))
        ctx.run("bash",out / "run.sh")


def A52(ctx):
    pkg = ctx.tmp / "Shift"
    cli(ctx, "new", "Shift", "-o", pkg)
    args = ["Shift", "-c", pkg]
    cli(ctx, "validate", *args)
    cli(ctx, "validate", *args, "--backend", "rtl")
    out = ctx.tmp / "stubs"
    cli(ctx, "stub", *args, "-o", out)
    source, = out.rglob("*.vul")
    rtl, = out.rglob("*.sv")
    assert "push__vld__" in rtl.read_text()
    source.write_text("// user behavior")
    cli(ctx, "stub", *args, "-o", out)
    assert source.read_text() == "// user behavior"
    # Keep testing signature mismatches for explicit implementations.
    behavior = pkg / "behavior.vul"
    behavior.write_text(behavior.read_text().replace("SERVICE_IMPL(push)", "SERVICE(push, ARG(T) data)"))
    interface = pkg / "interface.vul"
    interface.write_text(interface.read_text().replace("ARG(T)", "ARG(uint16_t)"))
    cli(ctx, "validate", *args, error="E_INTERFACE")
    from .component_stubs import check_stubs
    check_stubs(ctx)


def A53(ctx):
    lib = ctx.root / "example-component"
    args = ["FIFO", "-C", lib, "--param", "DEPTH=3", "--backend", "rtl"]
    assert any(row["module"] == "FIFO" for row in cli(ctx,"list","-C",lib))
    assert len(cli(ctx,"info",*args)["schema"]) == 4
    info = cli(ctx,"inspect",*args)
    assert info["derived"]["COUNT_WIDTH"] == 2 and info["sources"]["DEPTH"] == "explicit"
    assert info["sources"]["MODE"] == "default"
    assert info["spec"]["timing"]["capacity"] == 3
    assert info["timing_evidence"]["capacity"] == "range_checked"
    assert info["timing_evidence"]["latency"] == "unknown"
    for op in ("configure","validate","explain"):
        result = cli(ctx,op,*args)
        assert result["spec"] == info["spec"]
    assert result["provider"] == "normal" and any(not r["matched"] for r in result["rules"])
    sim = cli(ctx, "validate", *args[:-1], "sim")
    assert sim["provider"] == "fast" and sim["spec"] == result["spec"]
    assert sim["semantic_key"] == result["semantic_key"]


def A54(ctx):
    lib = ctx.root / "example-component"
    pkg = lib / "FIFO"
    archive = ctx.tmp / "fifo.vulcomp"
    cli(ctx,"pack",pkg,"-o",archive)
    unpacked = ctx.tmp / "unpacked"
    cli(ctx,"unpack",archive,"-o",unpacked)
    for source in (pkg, archive, unpacked):
        result = cli(ctx,"inspect","FIFO","-c",source)
        if source == pkg:
            key = result["semantic_key"]
        assert result["semantic_key"] == key
    cli(ctx,"generate","FIFO","-c",archive,"--backend","rtl","-o",ctx.tmp / "rtl")
    assert (ctx.tmp / "rtl/rtl/FIFO.sv").is_file()
    assert cli(ctx,"test","FIFO","-c",archive,"--cycles",12)["events"] > 0
    report = ctx.tmp / "diff.json"
    # A42 already builds and compares all BankedMemory backends in lite.
    component = "GeneratedCounter" if ctx.lite else "BankedMemory"
    result = cli(ctx,"diff",component,"-C",lib,"--cycles",12,
                 "--seed",ctx.seed,"--report",report, *([] if "circt" in ctx.backends else ["--no-circt"]))
    assert json.loads(report.read_text()) == result
    assert result["events"] > 0 and result["backends"] == ctx.backends


def check_component_guides(root, guide_dir):
    entry = guide_dir / "10-components.md"
    assert list(guide_dir.glob("10-*.md")) == [entry], guide_dir
    topics = sorted((guide_dir / "components").rglob("*.md"))
    assert {"usage", "examples", "bindings", "workflow", "stubs", "implementations",
            "packages", "dev", "protocol-v1", "refactor-status"} <= {p.stem.partition("-")[2] for p in topics}
    index = re.findall(r"\[(\d+)\. [^\]]+\]\(components/([^)]+\.md)\)", entry.read_text())
    assert index == [(f"{i:02d}", p.name) for i, p in enumerate(topics, 1)], entry
    for i, topic in enumerate(topics, 1):
        body = topic.read_text()
        assert topic.name.startswith(f"{i:02d}-") and body.startswith(f"# {i:02d}. "), topic
        assert "](../10-components.md)" in body, topic

    # The guide moves relative to the SDK, schemas and examples at build time.
    pages = {entry, *topics, *root.glob("doc/component/*.md"),
             *root.glob("example-component/**/README.md")}
    for page in pages | set(guide_dir.glob("*.md")) | {root / "README.md"}:
        if not page.is_file():
            continue
        for link in re.findall(r"\]\(([^() \n]+)\)", page.read_text()):
            if link.startswith(("http://", "https://")):
                continue
            if page not in pages and not re.search(r"10-component|components/", link):
                continue
            path, _, anchor = link.partition("#")
            target = page.parent / path if path else page
            # A broken relative link in install/ can still find a copy in build/.
            assert target.exists() and target.resolve().is_relative_to(root.resolve()), (page, link)
            if anchor:
                headings = re.findall(r"^#{1,6} (.+)$", target.read_text(), re.M)
                slugs = {re.sub(r"[^\w -]", "", h.lower()).replace(" ", "-") for h in headings}
                assert anchor in slugs, (page, link)


def A55(ctx):
    install = ctx.root / "build/install"
    for path in ["vulcomp","vulcomp-core","vulcomp_stub.py","sdk/vulcomp_sdk.py","sdk/vulcomp_vul.py",
                 "userguide/10-components.md",
                 "vulcomp_new.py", "vulcomp_config.py", "vulcomp_run.py", "vulcomp_dev.py", "vulcomp_common.py",
                 "vullib/vul_test.hpp", "doc/component/manifest.schema.json",
                 "doc/component/protocol-v1.md", "doc/component/protocol-v1.schema.json",
                 "doc/component/refactor-status.md", "doc/component/acceptance.json"]:
        assert (install / path).is_file()
    check_component_guides(ctx.root, ctx.root / "doc/userguide")
    for root in (ctx.root / "build", install):
        check_component_guides(root, root / "userguide")
    listing = ctx.run(install / "vulcomp","list","-C",install / "example-component","--json",cwd=ctx.tmp)
    assert {x["module"] for x in json.loads(listing)} >= {"DelayLine","FIFO","BankedMemory","ReductionTree"}
    for file in ("src/elaboration/session.cpp","tools/vulcomp","regression/generator_components_v1.py"):
        assert file in (ctx.root / "index.ai.md").read_text()


def A56(ctx):
    # Importing the package is insufficient, even for a real harness that
    # prints valid EVENT records from a different DUT.
    lib = ctx.root / "example-component"
    for action in ("test", "diff"):
        error = cli(ctx, action, "RegFile", "-C", lib, "--main", lib / "FIFO/tests/Main.utb",
                    error="E_BIND")["error"]
        assert "does not instantiate package RegFile" in error["message"]

    # Neither the parser nor the release-only provider can silently fall back
    # to the normal test settings. Put user types outside the harness folder.
    demo = ctx.root / "example/component_v1/typed_fifo"
    harness = ctx.tmp / "client"
    harness.mkdir()
    for name in ("Top.vul", "Main.utb"):
        shutil.copyfile(demo / name, harness / name)
    pkg = ctx.tmp / "FIFO"
    shutil.copytree(lib / "FIFO", pkg)
    manifest = pkg / "manifest.json"
    data = json.loads(manifest.read_text())
    for rule in data["implementations"]:
        rule["when"] = "target.release && (" + rule.get("when", "true") + ")"
    # The generator must see both the nominal nested type graph and the
    # resolved values, including a real bool and the release target.
    model = next(rule for rule in data["implementations"] if rule["id"] == "fast")
    (pkg / "gen.py").write_text(f'''from vulcomp_sdk import generate
@generate
def build(spec, module):
    item = spec.type("T")
    assert item.name == "DispatchOp" and item.width == 75
    tag = spec.type(item.fields[0]["type"])
    assert tag.name == "DispatchTag" and tag.fields[1]["offset"] == 5
    assert spec.value("ENABLE_FLUSH") is True and spec.target.release is True
    assert spec.value("DEPTH") == 5 and spec.value("MODE") == "FALL_THROUGH"
    module.emit_cpp_model({(pkg / model["source"]).read_text()!r}, "FifoModel",
                          {model["dependencies"]!r}, arbitration={model["arbitration"]!r})
''')
    data["implementations"].insert(0, {
        "id": "typed", "backend": ["sim"], "kind": "generator", "source": "gen.py",
        "when": "target.release && DEPTH == 5", "produces": ["cpp_model"]})
    manifest.write_text(json.dumps(data))
    archive = ctx.tmp / "FIFO.vulcomp"
    digest = cli(ctx, "pack", pkg, "-o", archive)["digest"]
    args = ["FIFO", "-c", archive, "--header", demo / "header.uh", "--cache", ctx.tmp / "cache",
            "--trust", "sha256:" + digest, "--option", "MODE=FALL_THROUGH",
            "--param", "ENABLE_FLUSH=WIDE && DEPTH > 1 && MODE == FALL_THROUGH"]
    main = ["--main", harness / "Main.utb"]
    # Use an alias in Top and reference both a parent parameter and a sibling
    # CLI binding. Standalone preview has the global .uh scope only.
    overrides = ["--type", "T=Item", "--param", "DEPTH=LANES + bitwidth(T)/25"]
    standalone = ["--type", "T=DispatchOp", "--param", "DEPTH=2 + bitwidth(T)/25"]
    preview = cli(ctx, "inspect", *args, *standalone)
    assert preview["parameters"] == {"DEPTH": 5, "ENABLE_FLUSH": True}
    assert preview["types"]["T"]["kind"] == "struct" and preview["types"]["T"]["width"] == 75
    assert preview["exports"]["values"]["Size"] == 5
    assert preview["options"]["MODE"] == "FALL_THROUGH"
    cli(ctx, "test", *args, *main, *overrides, error="E_PROVIDER")
    cli(ctx, "inspect", *args, "--param", "DEPTH=bitwidth(T)", "--type", "T=Int<DEPTH>", error="E_CYCLE")
    cli(ctx, "test", *args, *main, *overrides, "--param", "DEPTH=1", error="E_ARG")
    cli(ctx, "test", *args, *main, "--release", "--type", "T=uint32_t", "--param", "DEPTH=3",
        error="E_INTERFACE")
    result = cli(ctx, "diff", *args, *main, *overrides, "--release", *([] if "circt" in ctx.backends else ["--no-circt"]))
    assert result["release"] and result["events"] == 10 and result["backends"] == ctx.backends
    for route in result["backends"]:
        row, = result["instances"][route]
        assert row["semantic_key"] == preview["semantic_key"] and row["path"].endswith("::pending")
        assert row["provider"] == ("typed" if route == "sim" else "flush")
        for field in ("parameters", "types", "options", "derived"):
            assert row[field] == preview[field]
