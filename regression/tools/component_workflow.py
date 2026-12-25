"""End-to-end author regression, including negative checks of published evidence."""
import json
from pathlib import Path
import shutil
import zipfile

from .component_integration import cli


def check_distribution(ctx):
    pkg = ctx.tmp / "Stage"
    cli(ctx, "new", "Stage", "-o", pkg)
    cache = pkg / "private-cache"
    cache.mkdir()
    (cache / "private.log").write_text("not part of the release")
    archive = ctx.tmp / "Stage.vulcomp"
    args = [pkg, "--cache", cache]
    dry = cli(ctx, "pack", *args, "--dry-run", "-o", archive)
    assert not archive.exists()
    release = cli(ctx, "pack", *args, "-o", archive, "--verify", "--backend", "sim")
    assert release["verification"]["validation"]["compile"] == "PASS"
    with zipfile.ZipFile(archive) as z:
        assert z.namelist() == dry["files"]
        assert all("private-cache" not in path and path != ".vulcomp-stubs.json" for path in z.namelist())
    assert dry["digest"] == release["verified_digest"] == cli(ctx, "info", archive)["digest"]
    other = ctx.tmp / "other.vulcomp"
    cli(ctx, "pack", *args, "-o", other)
    assert archive.read_bytes() == other.read_bytes()
    info = cli(ctx, "explain", *args, "--circt")
    assert (info["target"]["backend"], info["target"]["route"]) == ("rtl", "circt")
    cli(ctx, "validate", *args, "--circt", "--backend", "sim", error="E_PROVIDER")
    cli(ctx, "test", *args, "--circt", "--no-circt", error="E_PROVIDER")
    report = ctx.tmp / "status.json"
    for level in ("schema", "interface", "elaboration"):
        check = cli(ctx, "validate", *args, "--level", level, "--report", report)
        assert check == json.loads(report.read_text())
        assert check["validation"][level] == "PASS" and check["validation"]["compile"] == "NOT_RUN"

    manifest = pkg / "manifest.json"
    original = manifest.read_text()
    for bad in (33, "../outside.utb", "tests/Main.cpp"):
        manifest.write_text(json.dumps({**json.loads(original), "test":bad}))
        invalid = cli(ctx, "test", *args, "--report", report, error="$.test")
        assert invalid == json.loads(report.read_text())
        assert invalid["validation"]["schema"] == "FAIL"
    manifest.write_text(original)

    # A type-correct signature with an undefined C++ helper must fail compile.
    body = pkg / "behavior.vul"
    body.write_text(body.read_text().replace("return value.get();", "return missing_helper();"))
    line = next(i for i, row in enumerate(body.read_text().splitlines(), 1) if "missing_helper" in row)
    failed = cli(ctx, "check", *args, "--backend", "sim", "--keep-on-failure",
                 "--report", report, error="E_COMPILE")
    assert failed == json.loads(report.read_text())
    assert failed["status"] == "FAIL" and failed["validation"]["compile"] == "FAIL"
    assert failed["validation"]["behavior"] == "NOT_RUN"
    assert any(d["file"] == str(body) and d["line"] == line for d in failed["diagnostics"])
    work = Path(failed["work_dir"])
    assert work.name.startswith("vulcomp-check-") and (work / "failure.json").exists()
    assert (work / "sim-build.log").is_file() and (work / "sim/build.sh").is_file()
    shutil.rmtree(work)
    body.unlink()
    cli(ctx, "pack", *args, "-o", ctx.tmp / "absent.vulcomp", error="E_DEPENDENCY")
    assert not (ctx.tmp / "absent.vulcomp").exists()

    # Check nested model adapters once for each specialized definition.
    child = ctx.tmp / "Model"
    cli(ctx, "new", "Model", "--template", "cpp-model", "-o", child)
    manifest = pkg / "manifest.json"
    data = json.loads(manifest.read_text())
    data["dependencies"] = {"Cell": {"module": "Model", "version": "1.0.0"}}
    manifest.write_text(json.dumps(data))
    body.write_text("""CHILD_INSTANCE(Cell, cells, dims=[2]);
USE_CHILD_SERVICE(cells[*], push, feed, ARG(T) data);
USE_CHILD_QUERY(cells[*], output, values, T);
SERVICE_IMPL(push) { feed<0>(data); }
QUERY_IMPL(output) { return values()[0]; }
""")
    cli(ctx, "validate", "Stage", "-c", child, "-c", pkg)
    model = child / "sim/Model.hpp"
    model.write_text(model.read_text().replace("void reset()", "void wrong_reset()"))
    error = cli(ctx, "validate", "Stage", "-c", child, "-c", pkg, error="E_INTERFACE")
    assert "Model::sim" in error["error"]["message"]

    gen = ctx.tmp / "Generated"
    cli(ctx, "new", "Generated", "--template", "generator", "-o", gen)
    (gen / "generate.py").write_text("raise RuntimeError('deliberate test failure')\n")
    failure = cli(ctx, "validate", gen, "--keep-on-failure", "--trust", gen,
                  "--cache", ctx.tmp / "generator-cache", error="E_GENERATOR")
    work = Path(failure["work_dir"])
    assert work.name.startswith("vulcomp-validate-") and "deliberate test failure" in failure["error"]["message"]
    assert list(work.rglob("request.json")) and list(work.glob("*.log"))
    shutil.rmtree(work)


def check_matrix(ctx):
    lib = ctx.root / "example-component"
    package = lib / "TaggedRegister"
    sample = package / "tests/packet.json"
    config = ctx.tmp / "config.json"
    args = ["TaggedRegister", "-C", lib]
    expected = cli(ctx, "configure", *args, "--config", sample, "--backend", "rtl", "-o", config)
    saved = json.loads(config.read_text())
    assert saved["parameters"]["TAG_BITS"] == "1 + bitwidth(T) / 8" and "trust" not in saved
    actual = cli(ctx, "explain", *args, "--config", config, "--no-circt")
    assert actual["target"]["backend"] == "rtl" and actual["semantic_key"] == expected["semantic_key"]
    assert actual["parameters"]["TAG_BITS"] == 10 and actual["binding_trace"]["T"]["width"] == 75
    assert actual["binding_trace"]["T"]["layer"] == "config"
    override = cli(ctx, "inspect", *args, "--config", config, "--param", "TAG_BITS=1+6")
    assert override["parameters"]["TAG_BITS"] == 7 and override["binding_trace"]["TAG_BITS"]["layer"] == "cli"

    archive = ctx.tmp / "TaggedRegister.vulcomp"
    cli(ctx, "pack", package, "-o", archive)
    # Saved configuration and the extracted harness refer to the same .uh.
    # Archived tests must not redeclare every global structure.
    packed = cli(ctx, "test", archive, "--config", config, "--backend", "sim", "--cycles", 3)
    assert packed["events"] == 3 and packed["instances"]["sim"][0]["parameters"]["TAG_BITS"] == 10

    # The same array has sixteen FIFOs with distinct parameters and providers.
    selected = ["FIFO", "-C", lib, "--main", lib / "FIFO/tests/Main.utb", "--instance", "top.lane[1].q"]
    result = cli(ctx, "explain", *selected, "--param", "DEPTH=D+3")
    row, = result["instances"]["sim"]
    assert row["path"] == "sim::top::lane[1]::q" and row["parameters"]["DEPTH"] == 4
    assert row["binding_trace"]["DEPTH"]["replaces"]["expression"] == "D"
    cli(ctx, "explain", "FIFO", "-C", lib, "--instance", "", error="E_ARG")

    targets = ctx.backends
    report = ctx.tmp / "matrix.json"
    result = cli(ctx, "test" if ctx.lite else "diff", *args, "--matrix", "--jobs", ctx.jobs,
                 "--report", report, *([] if ctx.circt else ["--no-circt"]))
    assert result == json.loads(report.read_text())
    assert result["passed"] == 2 and result["builds"] == 2 * len(targets)
    for row in result["cases"]:
        assert row["seeds"] == [37,38] and row["events"] == 32
        assert row["backends"] == targets
        for route in targets:
            instance, = row["instances"][route]
            assert instance["binding_trace"]["T"]["layer"] == "matrix"

    # A failing check must point back to the actual UTB in both driver families.
    broken = ctx.tmp / "broken"
    shutil.copytree(package, broken)
    source = broken / "tests/Main.utb"
    source.write_text(source.read_text().replace("VUL_EXPECT_EQ(value(), data);", "VUL_EXPECT_EQ(1, 0);"))
    line = next(i for i, text in enumerate(source.read_text().splitlines(), 1) if "VUL_EXPECT_EQ(1, 0)" in text)
    for route in (["sim"] if ctx.lite else ["sim", "rtl"]):
        failure = cli(ctx, "test", broken, "--backend", route, "--cycles", 2, error="E_EXPECT")
        assert failure["validation"]["behavior"] == "FAIL"
        assert any(d["file"] == str(source) and d["line"] == line for d in failure["diagnostics"])

    spec = ctx.tmp / "negative.json"
    spec.write_text(json.dumps({"cases": [
        {"name":"bad", "parameters":{"TAG_BITS":0}},
        {"name":"good", "parameters":{"TAG_BITS":5}},
        {"name":"repeat", "parameters":{"TAG_BITS":5}}]}))
    negative = cli(ctx, "validate", *args, "--matrix", spec, "--jobs", ctx.jobs,
                   "--report", report, error="E_CONSTRAINT")
    assert negative == json.loads(report.read_text())
    assert (negative["passed"], negative["failed"]) == (1, 1)
    assert negative["cases"][1]["labels"] == ["good", "repeat"]
    spec.write_text('{"parameters":{"T":["uint32_t"]}, "types":{"T":["Int<37>"]}}')
    cli(ctx, "test", *args, "--matrix", spec, error="duplicate matrix binding")
