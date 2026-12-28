"""Exercise new component templates, inherited declarations and safe stub updates."""
import json
from pathlib import Path

from .component_integration import cli
from .component_stubs import decode_code


CONDITIONAL = """INTERFACE() {
    TYPE_PARAMETER(T, uint32_t);
    BOOL_PARAMETER(EN, true);
    WHEN(EN) {
        SERVICE(pass, handshake=true, dims=[2], priority=5, ARG(T) in, RESP(T) out);
        QUERY(status, bool, debug=true);
    }
    WHEN(!EN) { SERVICE(pass, RESP(bool) flag); }
}
USE_VERSION(real);
VERSION(real) {
    WHEN(EN) {
        SERVICE_IMPL(pass, ready=true) { out = in; }
        QUERY_IMPL(status) { return true; }
    }
    WHEN(!EN) { SERVICE_IMPL(pass) { flag = true; } }
}
"""


def _conditional(ctx):
    src = ctx.tmp / "Conditional.vul"
    src.write_text(CONDITIONAL)
    args = ["validate", "Conditional", "-c", src, "--type", "T=Int<32+5>"]
    enabled = cli(ctx, *args)["spec"]
    port, = enabled["services"]
    assert port["handshake"] and port["dimensions"] == [2] and port["priority"] == 5
    assert [a["width"] for a in port["arguments"]] == [37, 37]
    assert enabled["queries"][0]["debug"]
    disabled = cli(ctx, *args, "--param", "EN=false")["spec"]
    assert not disabled["queries"] and not disabled["services"][0]["handshake"]
    for old, new in [
        ("pass, ready=true", "pass"),
        ("pass, ready=true", "unknown, ready=true"),
        ("SERVICE_IMPL(pass)", "SERVICE_IMPL(not-a-name)"),  # inactive branch, still invalid syntax
        ("QUERY_IMPL(status)", "QUERY_IMPL(status) { return false; } QUERY_IMPL(status)"),
        ("QUERY_IMPL(status) { return true; }", "QUERY_IMPL(status);"),
    ]:
        src.write_text(CONDITIONAL.replace(old, new))
        cli(ctx, *args, error="E_INTERFACE")
    src.write_text(CONDITIONAL.replace("SERVICE_IMPL(pass)", "SERVICE_IMPL(pass, ready=false)"))
    cli(ctx, *args, "--param", "EN=false", error="E_INTERFACE")

    # No default type is available. Structural errors still matter before
    # any concrete instance exists, and guard alternatives may share names.
    out = ctx.tmp / "conditional-stubs"
    args = ["stub", "Conditional", "-c", src, "-o", out]
    src.write_text("INTERFACE() { TYPE_PARAMETER(T); QUERY(x, T); QUERY(x, bool); }")
    cli(ctx, *args, error="E_INTERFACE")
    assert not out.exists()
    src.write_text(CONDITIONAL.replace("T, uint32_t", "T"))
    one = cli(ctx, *args, "--backend", "sim")
    assert one["semantic_key"] is None and not (out / "rtl").exists()
    assert cli(ctx, *args, "--check")["backends"] == ["sim"]
    two = cli(ctx, *args, "--backend", "rtl")
    providers = json.loads(Path(two["manifest"]).read_text())["implementations"]
    assert {impl["kind"] for impl in providers} == {"vul", "sv"}
    assert cli(ctx, *args, "--check")["status"] == "OK"


def _snapshot(pkg):
    return {path: path.read_bytes() for path in pkg.rglob("*") if path.is_file()}


def _shared(ctx, pkg):
    args = ["stub", pkg]
    interface = pkg / "interface.vul"
    behavior = pkg / "behavior.vul"
    interface.write_text(interface.read_text() + "SERVICE(clear);\n")
    behavior.write_text(behavior.read_text().replace("value.setnext(data);", "value.setnext(data); // keep"))
    before = _snapshot(pkg)
    cli(ctx, *args, "--check", error="E_STALE")
    patch = cli(ctx, *args, "--diff")
    assert "+SERVICE_IMPL(clear)" in decode_code(patch["diff"]) and len(patch["changes"]) == 1
    assert _snapshot(pkg) == before
    result = cli(ctx, *args, "--update")
    assert result["written"] == [str(behavior)]
    assert "SERVICE_IMPL(clear)" in behavior.read_text() and "// keep" in behavior.read_text()
    assert set(_snapshot(pkg)) == set(before)
    assert (pkg / "manifest.json").read_bytes() == before[pkg / "manifest.json"]
    assert cli(ctx, *args, "-o", pkg, "--check")["status"] == "OK"


def _maintenance(ctx, pkg):
    args = ["stub", "EditReg", "-c", pkg, "-o", pkg]
    interface = pkg / "interface.vul"
    sim = pkg / "sim/EditReg.vul"
    rtl = pkg / "rtl/EditReg.sv"
    sim.write_text(sim.read_text().replace("return value.get();", "return value.get(); // custom"))
    assert cli(ctx, *args, "--check")["status"] == "OK"
    interface.write_text(interface.read_text() + "QUERY(extra, uint32_t);\n")
    before = _snapshot(pkg)
    cli(ctx, *args, "--check", error="E_STALE")
    patch = cli(ctx, *args, "--diff")
    assert patch["status"] == "STALE" and "+QUERY_IMPL(extra)" in decode_code(patch["diff"])
    assert _snapshot(pkg) == before
    update = cli(ctx, *args, "--update")
    assert update["status"] == "OK" and len(update["written"]) == 3
    assert "return value.get(); // custom" in sim.read_text()
    assert "always_ff" in rtl.read_text() and "extra__query__" in rtl.read_text()
    assert not cli(ctx, *args, "--update")["written"]
    for route in ("sim", "rtl"):
        cli(ctx, "validate", "EditReg", "-c", pkg, "--backend", route)
    # A removal that overlaps hand-written code must leave the whole set intact.
    interface.write_text(interface.read_text().replace("QUERY(output, T);", ""))
    before = _snapshot(pkg)
    assert str(sim) in cli(ctx, *args, "--diff")["conflicts"]
    cli(ctx, *args, "--update", error="E_CONFLICT")
    assert _snapshot(pkg) == before
    unmanaged = ctx.tmp / "unmanaged"
    unmanaged.mkdir()
    (unmanaged / "manifest.stub.json").write_text("my own candidate")
    cli(ctx, *args[:-1], unmanaged, "--update", error="E_CONFLICT")
    assert not (unmanaged / "rtl").exists()
    linked = ctx.tmp / "linked"
    linked.mkdir()
    (linked / "sim").symlink_to(sim.parent, target_is_directory=True)
    cli(ctx, *args[:-1], linked, "--update", error="E_CONFLICT")
    assert _snapshot(pkg) == before


def check_author(ctx):
    _conditional(ctx)
    for template, sim, rtl in [
        ("single", "vul", "vul"), ("shared", "vul", "vul"), ("dual", "vul", "sv"),
        ("cpp-model", "cpp_model", "sv"), ("generator", "vul", "vul"),
    ]:
        pkg = ctx.tmp / ("EditReg.vul" if template == "single" else "author-" + template)
        create = ["new", "EditReg", "-o", pkg]
        if template != "shared":
            create += ["--template", template]
        assert cli(ctx, *create, "--type", "T=Int<13>")["template"] == template
        cli(ctx, *create, error="E_ARG")
        args = ["EditReg", "-c", pkg]
        if template == "generator":
            args += ["--trust", pkg]
        for backend, kind in [("sim", sim), ("rtl", rtl)]:
            result = cli(ctx, "validate", *args, "--backend", backend)
            assert result["kind"] == kind and result["spec"]["queries"][0]["width"] == 13
    _shared(ctx, ctx.tmp / "author-shared")
    pkg = ctx.tmp / "author-dual"
    args = ["EditReg", "-c", pkg, "--seed", str(ctx.seed), "--cycles", "3"]
    result = cli(ctx, "test", *args, "--type", "T=Int<37>")
    assert result["seed"] == ctx.seed and result["events"] == 3
    if not ctx.lite:
        header = ctx.tmp / "External.uh"
        header.write_text("""CONFIG(Bits, 32);
ENUM(Kind) { A, B };
STRUCT(Payload) { Int<Bits+5> x; Kind k; bool valid; };
""")
        result = cli(ctx, "diff", *args, "--header", header, "--type", "T=Payload",
                     *([] if ctx.circt else ["--no-circt"]))
        assert result["status"] == "PASS" and result["events"] == 3
    _maintenance(ctx, pkg)
