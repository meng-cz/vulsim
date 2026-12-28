"""In-memory, generator, cache and standalone consumer checks for VULIR-Static."""
import json
from pathlib import Path
import shutil
import subprocess

import static_checks as checks
from sample import write_sample
from tools.design_routes import BIN, ROOT, compile_replay, environment, invoke, simulate
from vulir_replay import prepare

PRODUCER = BIN / "vulstatic_producer"
CONSUMER = BIN / "vulstatic_consumer"


def linkage():
    checks.linkage(BIN, CONSUMER.name, "FULL")


def sample(work):
    package, saved, out = work / "sample", work / "saved", work / "out"
    doc = write_sample(package)
    known = {f.relative_to(package): f.read_bytes() for f in package.rglob("*") if f.is_file()}
    checks.isolated(CONSUMER, work, package, out, "--detach", "--resave", saved, "--repeat")
    assert not package.exists()
    assert known == {f.relative_to(saved): f.read_bytes() for f in saved.rglob("*") if f.is_file()}
    checks.counter(doc, out)
    assert len(list(out.rglob("*.sv"))) == 8
    checks.isolated(BIN / "vulbuild", work, "--static", saved, "-o", work / "cli")
    checks.compare(out, work / "cli", "rtl", False)
    for options in (["--ir", saved], ["--snapshot", saved], ["--backend", "rtl"], ["--emit-static"],
                    ["-c", saved], ["-C", saved], ["--asset", "x=rom"], ["--static", saved]):
        result = subprocess.run([BIN / "vulbuild", "--static", saved, *options, "-o", work / "bad"],
                                cwd=work, capture_output=True, text=True)
        assert result.returncode == 2 and "--static" in result.stderr and not (work / "bad").exists(), result
    assert known == {f.relative_to(saved): f.read_bytes() for f in saved.rglob("*") if f.is_file()}


def setup(work, name):
    source = work / name
    prepare(source, name)
    for directory in ("config", "vullib"):
        shutil.copytree(BIN / directory, source / directory)
    return source


def produce(source, route, *flags, suffix=""):
    result = source.parent / (source.name + "-" + route + suffix)
    # Reuse the S05 prodcon fixture with nested private driver headers. A
    # direct emitter that skipped input capture would omit those files.
    direct = source.name == "prodcon" and route in ("sim", "rtl") and not flags
    invoke(source.parent, PRODUCER, source, result, route, *flags, *(["--direct"] if direct else []))
    if direct:
        checks.compare(result / "reference", result / "direct", route)
    return result


def consume(result, route, repeat=False):
    package, out = result / "snapshot", result / "out"
    doc = checks.manifest(package)
    checks.isolated(CONSUMER, result, package, out, "--detach", *(["--repeat"] if repeat else []))
    assert not package.exists()
    checks.compare(result / "reference", out, route, "driver" in doc)
    return doc


def expect_failure(source, route, reason):
    output = source.parent / "rejected"
    result = subprocess.run([PRODUCER, source, output, route], cwd=source.parent, text=True,
                            capture_output=True, env=environment(source.parent))
    assert result.returncode == 1 and reason in result.stderr and not output.exists(), result


def private_rom(work):
    source = setup(work, "component_variants")
    initial = produce(source, "sim")
    (source / "library/StepCounter/sim/table.hex").write_bytes(b"33\n")
    changed = produce(source, "sim", suffix="-changed")
    shutil.rmtree(source)
    before = consume(initial, "sim")
    after = consume(changed, "sim")
    for doc, result, expected in ((before, initial, b"11\n"), (after, changed, b"33\n")):
        checks.variants(doc)
        folder = result / "out/components/StepCounter/sim"
        assert (folder / "table.hex").read_bytes() == expected
        assert (folder / "private/table.hex").read_bytes() == b"22\n"
    assert before["snapshotId"] != after["snapshotId"]


def dynamic(work):
    source = setup(work, "generated")
    expect_failure(source, "sim", "not trusted")
    cold = produce(source, "sim", "--trust")
    cached = list((source / "cache").rglob("result.json"))
    assert cached
    warm = produce(source, "sim", "--trust", suffix="-warm")
    rtl = produce(source, "rtl", "--trust")
    shutil.rmtree(source)
    elsewhere = work / "elsewhere"
    elsewhere.mkdir()
    (elsewhere / "tmp").mkdir()
    relocated = setup(elsewhere, "generated")
    copy = produce(relocated, "sim", "--trust")
    shutil.rmtree(relocated)
    for other in (warm, copy):
        assert (other / "snapshot/static.json").read_bytes() == (cold / "snapshot/static.json").read_bytes()
    for result, route in ((cold, "sim"), (rtl, "rtl")):
        doc = consume(result, route)
        generated = [d for d in doc["definitions"] if d["module"] == "GeneratedCounter"]
        assert sorted(sorted(p["name"] for p in d["ports"]) for d in generated) == [
            ["ahead1", "ahead2", "ahead3", "count"], ["count"]]


def cpp_model(work):
    source = setup(work, "component_v1/typed_fifo")
    (source.parent / "tmp").mkdir()
    pkg = source / "library/FIFO"
    shutil.copytree(ROOT / "example-component/FIFO", pkg)
    path = pkg / "manifest.json"
    manifest = json.loads(path.read_text())
    fast = next(i for i in manifest["implementations"] if i["kind"] == "cpp_model")
    model = (pkg / fast["source"]).read_text()
    extra = {"z.cpp": "int first() { return 1; }\n", "a.cpp": "int second() { return 2; }\n"}
    (pkg / "gen.py").write_text(
        "from vulcomp_sdk import generate\n@generate\ndef emit(spec, module):\n"
        f"    module.emit_cpp_model({model!r}, 'FifoModel', {fast['dependencies']!r}, "
        f"files={extra!r}, arbitration={fast['arbitration']!r})\n")
    fast.clear()
    fast.update(id="generated", kind="generator", backend=["sim"], source="gen.py", produces=["cpp_model"])
    path.write_text(json.dumps(manifest))
    result = produce(source, "sim", "--trust")
    # Deactivate the conditional flush service. First exercise the explicit
    # tie in the published package, then an inactive shape on the same pin.
    top = source / "design/Top.vul"
    top.write_text(top.read_text().replace("PARAM(ENABLE_FLUSH)=WIDE", "PARAM(ENABLE_FLUSH)=false"))
    tied = produce(source, "rtl", suffix="-tie")
    normal = next(i for i in manifest["implementations"] if i["id"] == "normal")
    del normal["ports"]
    normal["port_shapes"] = {"flush__vld__": {"input": True, "enabled": "HAS_FLUSH"}}
    path.write_text(json.dumps(manifest))
    pins = pkg / "rtl/FIFO.sv"
    pins.write_text(pins.read_text().replace("parameter int WIDTH", "parameter int HAS_FLUSH = 0, parameter int WIDTH"))
    inactive = produce(source, "rtl", suffix="-inactive")
    pins.write_text(pins.read_text().replace("count__query__", "wrong_pin"))
    expect_failure(source, "rtl", "E_INTERFACE")
    shutil.rmtree(source)
    for frozen, kind, value in ((tied, "tie", "1'b0"), (inactive, "inactive", "'0")):
        impl = consume(frozen, "rtl")["definitions"][1]["implementation"]
        pin, = [p for p in impl["pins"] if p["physical"] == "flush__vld__"]
        assert pin["kind"] == kind
        if kind == "inactive":
            assert pin["input"] and not pin["array"] and impl["parameters"]["HAS_FLUSH"] == "0"
        assert f".flush__vld__({value})" in (frozen / "out/sim/top.sv").read_text()
    doc = consume(result, "sim")
    unit, = doc["inputs"]["units"]
    sources = [checks.ref(doc["files"], name)["path"] for name in unit["sources"]]
    assert len(sources) == 2 and {Path(s).name for s in sources} == set(extra)
    out = result / "out"
    for name in sources:
        assert "namespace vulcomp_model_" in (out / name).read_text()
    script = (out / "build.sh").read_text()
    assert script.index(sources[0]) < script.index(sources[1])
    stdout = simulate(compile_replay(out, "sim"), out, {})
    assert b"pending.push" in stdout and b"pending.pop" in stdout


def array_state(source):
    # Keep the original lane chain and observe each register separately after
    # the propagated call. All four lanes must still share a single definition.
    folder = source / "design"
    lane = folder / "LineNode.vul"
    lane.write_text(lane.read_text().replace("INTERFACE() {", "INTERFACE() { QUERY(record, uint32_t);")
                    .replace("REGISTER(datareg,", "QUERY(record, uint32_t) { return datareg.get(); }\nREGISTER(datareg,"))
    top = folder / "Top.vul"
    top.write_text(top.read_text().replace("INTERFACE() {", "INTERFACE() { QUERY(packed, uint32_t);") +
                   "\nUSE_CHILD_QUERY(lane[*], record, samples, uint32_t);\n"
                   "QUERY(packed, uint32_t) { auto a=samples(); return a[0]+(a[1]<<8)+(a[2]<<16)+(a[3]<<24); }\n")
    main = folder / "Main.utb"
    main.write_text(main.read_text().replace("SIMULATION() {", "QUERY(packed, uint32_t);\nSIMULATION() {\n"
                                            "    sim_reset(); assert(packed()==0); sim_nextcycle();\n"
                                            "    assert(packed()==0x08070605u);"))
    return produce(source, "sim", suffix="-state")


def array_shapes(work):
    source = setup(work, "array1d")
    state = array_state(source)
    design = source / "design"
    (design / "Lane.vul").write_text(
        "PARAMETER(STEP, 7);\nREGISTER(datareg, uint32_t) { datareg = STEP; }\n"
        "TICK_IMPL() { datareg.setnext(datareg.get() + 1u); }\n"
        "QUERY(value, uint32_t) { return datareg.get(); }\n")
    (design / "Top.vul").write_text(
        "CHILD_INSTANCE(Lane, lane, dims=[4], PARAM(STEP)=COORD(0));\n"
        "CHILD_INSTANCE(Lane, lane__v1);\nCHILD_INSTANCE(Lane, single, dims=[1]);\n"
        "USE_CHILD_QUERY(lane[*], value, values, uint32_t);\n"
        "QUERY(sum, uint32_t) { auto a=values(); return a[0]+a[1]+a[2]+a[3]; }\n")
    (design / "Main.utb").write_text(
        'TOP("Top.vul");\nQUERY(sum, uint32_t);\nSIMULATION() { sim_reset(); '
        'assert(sum()==6); sim_nextcycle(); assert(sum()==10); }\n')
    result = produce(source, "sim")
    shutil.rmtree(source)
    shared = consume(state, "sim")
    assert len(shared["definitions"]) == 2 and len(shared["instances"]) == 5
    simulate(compile_replay(state / "out", "sim"), state / "out", {})
    doc = consume(result, "sim")
    children = doc["instances"][0]["children"]
    assert sorted((c["slot"], c["coord"]) for c in children if c["slot"] != "lane") == [
        ("lane__v1", []), ("single", [0])]
    assert [checks.ref(doc["instances"], c["instance"])["variant"]
            for c in children if c["slot"] == "lane"] == [0, 2, 3, 4]
    out = result / "out"
    simulate(compile_replay(out, "sim"), out, {})


def run(work, lite):
    (work / "tmp").mkdir()
    linkage()
    sample(work)
    source = setup(work, "counter13")
    result = produce(source, "rtl", "--counter", "--release")
    shutil.rmtree(source)
    checks.counter(consume(result, "rtl"), result / "out")
    private_rom(work)
    if lite:
        return
    source = setup(work, "prodcon")
    plain = produce(source, "rtl", "--release")
    test = produce(source, "rtl", "--release", "--test-driver", suffix="-test")
    shutil.rmtree(source)
    assert "driver" not in consume(plain, "rtl")
    assert "driver" in consume(test, "rtl", repeat=True)
    source = setup(work, "array1d")
    module = produce(source, "rtl", "--module-only")
    shutil.rmtree(source)
    assert "driver" not in consume(module, "rtl")
    array_shapes(work)
    dynamic(work)
    cpp_model(work)
