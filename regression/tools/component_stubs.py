"""A52. Stub a symbolic interface once and consume it under different bindings."""
import base64
import json
from pathlib import Path
import shutil

from .component_integration import cli


def decode_code(value):
    """Independent check of canonical Auto output in stub baselines and patches."""
    assert set(value) == {"lang", "text"}
    text = value["text"]
    if value["lang"] == "vulcpp":
        assert "\n" not in text and "\r" not in text
        return text
    assert value["lang"] == "vulcppb64"
    data = base64.b64decode(text, validate=True)
    assert base64.b64encode(data).decode() == text and (b"\n" in data or b"\r" in data)
    return data.decode()


MIXED = """INTERFACE() {
    TYPE_PARAMETER(T, uint32_t);
    PARAMETER(N, 2);
    BOOL_PARAMETER(ON, true);
    OPTION_PARAMETER(MODE, NORMAL, NORMAL, FAST);
    DERIVED(W, bitwidth(T) + clog2(N+1));
    EXPORT_TYPE(Result, Int<W>);
    SERVICE(drive, handshake=1, dims=[N, N+1], priority=N,
            ARG(T) x, RESP(Result) v, ARG(bool) ok);
    WHEN(ON) {
        ASYNCENQ(a, type=T, width=N);
        ASYNCDEQ(b, type=Result, width=N+1);
        SERVICE(other, ARG(T) data);
        QUERY(seen, Result);
        WHEN(MODE == NORMAL) {
            REQUEST(outgoing, dims=[N+2], handshake=true, RESP(T) value, ARG(Int<W>) idx);
        }
    }
    WHEN(!ON) {
        SERVICE(other, dims=[N], RESP(Int<W>) data);
    }
}
"""


def check_stubs(ctx):
    source = ctx.tmp / "Mixed.vul"
    pkg = ctx.tmp / "Mixed"
    source.write_text(MIXED)
    # Generate with an inactive branch. The implementation must still contain it.
    args = ["stub", "Mixed", "-c", source, "-o", pkg]
    result = cli(ctx, *args, "--param", "ON=false", "--type", "T=Int<13>")
    assert result["generic"] and not result["preserved"]
    vul = pkg / "sim/Mixed.vul"
    rtl = pkg / "rtl/Mixed.sv"
    state = json.loads((pkg / ".vulcomp-stubs.json").read_bytes())
    assert state["format_version"] == 2
    for file, value in state["bases"].items():
        plain = decode_code(value) if file.endswith(".vul") else value
        assert plain.encode() == (pkg / file).read_bytes()
    assert "WHEN(MODE == NORMAL)" in vul.read_text() and "ready=false" in vul.read_text()
    assert "ARG(T) x, RESP(Result) v, ARG(bool) ok" in vul.read_text()
    assert "dims=[N, N+1]" in vul.read_text() and "priority=N" in vul.read_text()
    assert "vul_alt_other_data__" in rtl.read_text() and "HAS_outgoing__vld__" in rtl.read_text()
    manifest = Path(result["manifest"])
    original = {Path(name): Path(name).read_bytes() for name in result["written"]}
    for path in original:
        path.write_bytes(original[path] + b"\n")
    repeated = cli(ctx, *args, "--param", "N=4")
    assert not repeated["written"] and set(map(Path, repeated["preserved"])) == set(original)
    assert all(path.read_bytes() == text + b"\n" for path, text in original.items())
    # The public subset changes, including array rank and pin direction for other.
    active = pkg / "manifest.json"
    manifest.rename(active)
    for enabled, mode, bits in [("true", "NORMAL", 37), ("true", "FAST", 8), ("false", "FAST", 13)]:
        variants = ["validate", "Mixed", "-c", pkg, "--param", "N=3", "--param", "ON=" + enabled,
                    "--option", "MODE=" + mode, "--type", f"T=Int<{bits}>"]
        sim = cli(ctx, *variants, "--backend", "sim")
        sv = cli(ctx, *variants, "--backend", "rtl")
        assert sim["pins"] == sv["pins"] and (sim["kind"], sv["kind"]) == ("vul", "sv")
        pins = {pin["name"]: pin for pin in sv["pins"]}
        assert pins["drive_v__"]["count"] == 12 and pins["drive_v__"]["width"] == bits + 2
        assert pins["other_data__"]["input"] == (enabled == "true")
        assert ("outgoing__rdy__" in pins) == (enabled == "true" and mode == "NORMAL")
        if enabled == "true":
            assert pins["__vul_async_port_a_data"]["width"] == bits * 3
            assert pins["__vul_async_port_b_data"]["width"] == (bits + 2) * 4
    # Negative controls for malformed mappings and a binding which cannot exist.
    rules = json.loads(active.read_text())
    shape = rules["implementations"][1]["port_shapes"]["drive_v__"]
    shape["count"] = shape["width"]
    active.write_text(json.dumps(rules))
    cli(ctx, "validate", "Mixed", "-c", pkg, "--backend", "rtl", error="duplicate SV parameter")
    shape["count"] = "bad name"
    active.write_text(json.dumps(rules))
    cli(ctx, "validate", "Mixed", "-c", pkg, "--backend", "rtl", error="E_PROVIDER")
    lib = ctx.root / "example-component"
    bad = ctx.tmp / "bad-stubs"
    cli(ctx, "stub", "GeneratedCounter", "-C", lib, "-o", bad, error="dynamic describe")
    cli(ctx, "stub", "FIFO", "-C", lib, "-o", bad, "--param", "DEPTH=0", error="E_CONSTRAINT")
    assert not bad.exists()
    dynamic = ctx.tmp / "dynamic"
    selected = cli(ctx, "stub", "GeneratedCounter", "-C", lib, "--trust", lib / "GeneratedCounter",
                   "--param", "LOOKAHEAD=1+2", "-o", dynamic)
    assert not selected["generic"] and selected["specialization"]["parameters"]["LOOKAHEAD"] == 3
    shutil.copyfile(lib / "GeneratedCounter/generate.py", dynamic / "generate.py")
    Path(selected["manifest"]).rename(dynamic / "manifest.json")
    validate = ["validate", "GeneratedCounter", "-c", dynamic, "--trust", dynamic]
    for backend in ("sim", "rtl"):
        desc = cli(ctx, *validate, "--backend", backend, "--param", "LOOKAHEAD=3")
        assert {q["name"] for q in desc["spec"]["queries"]} == {"count", "ahead1", "ahead2", "ahead3"}
    cli(ctx, *validate, "--param", "LOOKAHEAD=2", error="E_PROVIDER")
    if not ctx.lite:
        _compile_pair(ctx, lib)


def _compile_pair(ctx, lib):
    # Verilator and simgen consume two different specializations of the same
    # module at once. The untouched skeleton is intentionally idle.
    pkg = ctx.tmp / "fifo-stubs"
    result = cli(ctx, "stub", "FIFO", "-C", lib, "-o", pkg)
    shutil.copyfile(lib / "FIFO/interface.vul", pkg / "interface.vul")
    Path(result["manifest"]).rename(pkg / "manifest.json")
    bench = ctx.tmp / "fifo-project"
    bench.mkdir()
    (bench / "Top.vul").write_text("""CHILD_INSTANCE(FIFO, a, PARAM(DEPTH)=2);
CHILD_INSTANCE(FIFO, b, PARAM(DEPTH)=15, PARAM(ENABLE_FLUSH)=true, TYPE(T)=Int<37>);
USE_CHILD_SERVICE(a, enq, put, ARG(uint32_t) data);
USE_CHILD_SERVICE(b, flush, clear);
USE_CHILD_SERVICE(b, cycle, offer, ARG(bool) in_valid, ARG(Int<37>) data, ARG(bool) out_valid,
                  RESP(bool) in_ready, RESP(bool) out_ready, RESP(Int<37>) item);
USE_CHILD_QUERY(a, count, small, TYPEOF(a, Count));
USE_CHILD_QUERY(b, count, large, TYPEOF(b, Count));
SERVICE(drive, RESP(bool) accepted) {
    clear();
    bool push = false, pop = false;
    Int<37> item = 0;
    offer(true, Int<37>(22), true, push, pop, item);
    bool entered = put(10);
    accepted = entered || push || pop;
}
QUERY(used, uint32_t) { return small().to<uint32_t>() + large().to<uint32_t>(); }
""")
    main = bench / "Main.utb"
    main.write_text(r'''TOP("Top.vul");
REQUEST(drive, RESP(bool) accepted);
QUERY(used, uint32_t);
SIMULATION() {
    sim_reset();
    bool accepted = true;
    drive(accepted);
    sim_nextcycle();
    printf("EVENT root %u %u\n", accepted, used());
    assert(!accepted && used() == 0);
}
''')
    diff = cli(ctx, "diff", "FIFO", "-c", pkg, "--main", main, *([] if ctx.circt else ["--no-circt"]))
    assert diff["status"] == "PASS" and diff["events"] == 1
