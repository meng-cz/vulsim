"""Provider authoring checks shared by lite and full component regressions."""
import json
import os
from pathlib import Path
import shutil
import sys

from .component_integration import cli


SCRIPT = '''from vulcomp_sdk import Description, Module, Spec, describe, generate

@describe
def layout(spec: Spec) -> Description:
    assert spec.schema["N"].kind == "int" and spec.target is None
    return Description("QUERY(count, uint32_t);", ((spec.integer("N") > 0, "bad N"),))

@generate
def build(spec: Spec, module: Module) -> None:
    assert spec.integer("N") == 42 and spec.boolean("ENABLE")
    assert spec.option("MODE") == "FAST"
    assert spec.type("T").field("payload").width == 37
    assert spec.type("T").fields[0]["type"] == "DispatchTag"
    assert spec.type("DispatchTag").field("speculative").offset == 5
    assert spec.services["push"].arguments[0].width == spec.queries["item"].width == 75
    assert spec.target.backend in ("sim", "rtl")
    module.register("slot", "T")
    module.service("push", "slot.setnext(data);", ready=True)
    module.query("item", "slot.get()")
    module.emit_vul()
'''

PUBLIC = """TYPE_PARAMETER(T, uint32_t);
PARAMETER(N, 2);
BOOL_PARAMETER(ENABLE, true);
OPTION_PARAMETER(MODE, NORMAL, NORMAL, FAST);
SERVICE(push, handshake=true, ARG(T) data);
QUERY(item, T);
"""


OBJECT_SCRIPT = '''from vulcomp_sdk import (
    VulArg, VulAssign, VulDerived, VulExportType, VulExportValue, VulInterface, VulModule, VulQuery, VulQueryImpl,
    VulRegister, VulRequire, VulResp, VulService, VulServiceImpl, VulWhen, describe, generate,
)

@describe
def layout(spec):
    interface = VulInterface([VulRequire("N > 0", "N must be positive")])
    interface.append(VulQuery(name="item", type="T"))
    interface.extend([
        VulService("push", arguments=[VulArg("data", "T"), VulResp("previous", "T")], handshake=True),
        VulDerived("W", "N + bitwidth(T)"),
        VulExportType("Payload", "T"),
        VulExportValue("Width", "W"),
        VulWhen("ENABLE && MODE == FAST", [VulQuery("extra", "Int<W>")]),
    ])
    return interface

@generate
def build(spec):
    slot = VulRegister("slot", "T")
    push = [VulAssign("previous", slot.get()), slot.setnext("data")]
    body = VulModule([slot, VulServiceImpl("push", push, ready=True), VulQueryImpl("item", slot.get())])
    if "extra" in spec.queries:
        body.append(VulQueryImpl("extra", spec.integer("N")))
    return body
'''


def _fixture(root):
    package = root / "Echo"
    package.mkdir()
    (package / "gen.py").write_text(SCRIPT)
    (package / "interface.vul").write_text(PUBLIC)
    manifest = {
        "format_version": 1, "module": "Echo", "version": "1.0.0", "interface": "interface.vul",
        "x-org": {"support": "local"}, "extensions": {"notes": []},
        "implementations": [{"id": "emit", "backend": ["sim", "rtl"], "kind": "generator",
                              "source": "gen.py", "produces": ["vul"], "x-owner": "test"}],
    }
    (package / "manifest.json").write_text(json.dumps(manifest, indent=2))
    return package


def _check_sdk(ctx, work, package, bindings):
    report = work / "preview.json"
    preview = cli(ctx, "explain", package, *bindings, "--report", report)
    assert preview["provider"] == "emit" and preview["types"]["T"]["width"] == 75
    args = ["--script", package / "gen.py"]
    cli(ctx, "replay", report, *args, "-o", work / "untrusted", error="E_TRUST")
    assert not (work / "untrusted").exists()
    args.extend(["--trust", package])
    fixture = cli(ctx, "replay", report, *args, "-o", work / "fixture")
    assert fixture["fixture"] and fixture["response"]["kind"] == "vul"
    request = Path(fixture["request"])
    captured = cli(ctx, "replay", request, *args, "-o", work / "captured")
    assert not captured["fixture"] and captured["response"] == fixture["response"]
    cli(ctx, "replay", request, *args, "-o", work / "captured", error="E_ARG")

    describe = json.loads(request.read_text())
    for key in ("provider", "module", "target", "spec"):
        del describe[key]
    describe.update(operation="describe", schema=preview["schema"])
    path = work / "describe.json"
    path.write_text(json.dumps(describe))
    result = cli(ctx, "replay", path, *args, "-o", work / "describe")
    assert result["response"]["constraints"] == [{"ok": True, "message": "bad N"}]
    # Even when an unrelated application uses --input, importing a provider
    # must never touch its command line or invoke its decorated callbacks.
    ctx.run(sys.executable, "-B", "-c", """
import json, sys
from pathlib import Path
script, sdk, report, dest = map(Path, sys.argv[1:5])
sys.path[:0] = [str(script), str(sdk)]
import gen
from vulcomp_sdk import (
    Description, Module, Spec, VulArg, VulAsyncDeq, VulAsyncEnq, VulInterface, VulModule,
    VulQuery, VulQueryImpl, VulRegister, VulRequest, VulServiceImpl, run,
)
spec = Spec.from_preview(json.loads(report.read_text()))
assert run(spec, gen.build, dest)["kind"] == "vul"
module = Module(spec, dest)
module.child("Other", "cells", parameters={"N":"N+1"}, types={"T":"T"},
             options={"MODE":"FAST"}, dims=[2, "N"])
module.forward_service("push", "cells[0][0]", "write")
assert "PARAM(N)=N+1" in module.lines[0] and "TYPE(T)=T" in module.lines[0]
assert "CONNECT_S_CS(push, cells[0][0], write);" == module.lines[1]
draft = Spec(json.loads((report.parent / "describe.json").read_text()))
ports = [VulQuery("item", "T")]
for i, value in enumerate((ports, tuple(ports), Description(VulInterface(ports)), ports[0])):
    result = run(draft, lambda _: value, dest / f"{i}.json")
    assert result["interface"].strip() == VulInterface(ports).render().strip()
draft_ports = VulInterface([
    VulRequest("send", [VulArg("word", "T")], handshake=True, dims=[1, "N"]),
    VulAsyncEnq("tx", "T", width=2), VulAsyncDeq("rx"),
])
assert draft_ports.render().splitlines() == [
    "REQUEST(send, handshake=true, dims=[1, N], ARG(T) word);",
    "ASYNCENQ(tx, type=T, width=2);", "ASYNCDEQ(rx);",
]
slot = VulRegister("slot", "T")
module.append(slot)
module.extend([VulServiceImpl("push", [slot.setnext("data")], ready=True), VulQueryImpl("item", slot.get())])
assert module.lines[-1] == "QUERY_IMPL(item) { return slot.get(); }"


def mixed(spec, module):
    module.emit_vul()
    return VulModule()


for callback in [lambda: spec.integer("ENABLE"), lambda: spec.boolean("N"),
                 lambda: module.service("push", ""), lambda: module.query("unknown", "0"),
                 lambda: VulInterface([VulQuery("bad name", "T")]).render(),
                 lambda: VulInterface([VulQuery("item", "T", body="return 0;")]),
                 lambda: VulInterface([slot]),
                 lambda: VulQueryImpl("item", 0, body=[]).render(),
                 lambda: VulModule([VulServiceImpl("push", [])]).render(spec),
                 lambda: run(spec, mixed, dest / "mixed"),
                 lambda: run(spec, lambda *_: VulModule([VulQueryImpl("unknown", 0)]), dest / "bad")]:
    try:
        callback()
    except (TypeError, ValueError, KeyError):
        continue
    raise AssertionError("expected an SDK diagnostic")
""", package, ctx.root / "sdk", report, work / "inline", "--input", "unrelated")
    for backend in ctx.backends:
        result = cli(ctx, "ide", package, *bindings, "--backend", backend, "--trust", package)
        assert result["stage"] == "validate" and result["diagnostics"] == []
    if not ctx.lite:
        # A late failure after generator success preserves a protocol fixture
        # even if the second invocation never launches the executable.
        flags = ["generate", package, *bindings, "--trust", package, "--cache", work / "cache"]
        for warm in (False, True):
            if warm:
                cli(ctx, *flags, "-o", work / "out")
            result = json.loads(ctx.run(ctx.root / "build/vulcomp", *flags, "--keep-on-failure",
                                       "-o", work / "captured", "--json", error="output is not empty",
                                       env=dict(os.environ, TMPDIR=str(work))))
            [request] = Path(result["work_dir"]).rglob("request.json")
            assert ("cached" in request.parts) == warm
            assert json.loads(request.read_text())["module"].startswith("Echo_g")
            assert not cli(ctx, "replay", request, *args, "-o", work / f"replay-{warm}")["fixture"]


def _check_objects(ctx, work, package, bindings):
    dynamic = work / "Dynamic"
    dynamic.mkdir()
    (dynamic / "gen.py").write_text(OBJECT_SCRIPT)
    manifest = json.loads((package / "manifest.json").read_text())
    manifest.update(module="Dynamic", interface={"describe": "gen.py", "parameters": [
        {"kind": "type", "name": "T"}, {"kind": "int", "name": "N", "default": 2},
        {"kind": "bool", "name": "ENABLE", "default": True},
        {"kind": "option", "name": "MODE", "default": "NORMAL", "options": ["NORMAL", "FAST"]},
    ]})
    (dynamic / "manifest.json").write_text(json.dumps(manifest))
    args = [dynamic, *bindings, "--trust", dynamic, "--cache", work / "object-cache"]
    report, out = work / "object.json", work / "object-vul"
    preview = cli(ctx, "inspect", *args, "--report", report)
    assert preview["stats"]["describe_calls"] == 1 and preview["stats"]["generate_calls"] == 0
    assert preview["exports"]["values"]["Width"] == 117 and preview["exports"]["types"]["Payload"]["width"] == 75
    assert {q["name"]: q["width"] for q in preview["spec"]["queries"]} == {"item": 75, "extra": 117}
    service, = preview["spec"]["services"]
    assert service["handshake"] and [a["direction"] for a in service["arguments"]] == ["ARG", "RESP"]
    assert cli(ctx, "generate", *args, "-o", out)["spec"] == preview["spec"]
    source, = out.glob("*.vul")
    replay = cli(ctx, "replay", report, "--script", dynamic / "gen.py", "--trust", dynamic,
                 "-o", work / "object-replay")
    assert source.read_bytes() == Path(replay["result"]).with_name(replay["response"]["entry"]).read_bytes()
    for backend in ctx.backends:
        assert cli(ctx, "validate", *args, "--backend", backend)["spec"] == preview["spec"]
    disabled = cli(ctx, "validate", *args, "--param", "ENABLE=false")
    assert [q["name"] for q in disabled["spec"]["queries"]] == ["item"]


def _check_ide(ctx, work, package, bindings):
    ide = cli(ctx, "ide", package, "--ide-mode", "complete", *bindings)
    assert "DispatchOp" in ide["items"][0]["body"] and "42" in ide["items"][0]["body"]
    vscode = work / ".vscode"
    result = cli(ctx, "ide", package, "--ide-mode", "config", *bindings, "-o", vscode)
    assert result["settings"]["json.schemas"][0]["url"].endswith("/doc/component/manifest.schema.json")
    snippets = json.loads((vscode / "vulcomp.code-snippets").read_text())
    assert snippets["Echo.push"]["body"].startswith("USE_CHILD_SERVICE(")
    cli(ctx, "ide", "--ide-mode", "config", "-o", vscode, error="E_ARG")

    broken = work / "broken"
    shutil.copytree(package, broken)
    manifest = broken / "manifest.json"
    original = manifest.read_text()
    manifest.write_text(original.replace('"id":', '"whne": "false", "id":'))
    issue, = cli(ctx, "ide", broken, error="E_PROVIDER")["diagnostics"]
    assert issue["path"] == "$.implementations[0].whne" and "did you mean 'when'" in issue["message"]
    assert "whne" in manifest.read_text().splitlines()[issue["line"]-1]
    manifest.write_text(original.replace('"x-org":', '"descriptino":'))
    cli(ctx, "info", broken, error="$.descriptino")
    manifest.write_text(original.replace('"x-org":', '"dependencies": {"Foo":{"module":"A","verison":"1"}}, "x-org":'))
    cli(ctx, "info", broken, error="$.dependencies.Foo.verison")
    manifest.write_text('{"module":"Echo",\n')
    issue, = cli(ctx, "ide", broken, error="E_ARG")["diagnostics"]
    assert issue["file"] == str(manifest) and issue["line"] == 2
    manifest.write_text(original)
    (broken / "interface.vul").write_text(PUBLIC + "UNKNOWN_PORT();\n")
    issue, = cli(ctx, "ide", broken, error="UNKNOWN_PORT")["diagnostics"]
    assert issue["file"].endswith("/interface.vul") and issue["line"] == 7


def _check_versions(ctx, work, package, bindings):
    newer = work / "next"
    result = cli(ctx, "migrate", package, "--version", "1.1.0", "-o", newer)
    assert result["to"] == "1.1.0" and not result["legacy"]
    assert json.loads((package / "manifest.json").read_text())["version"] == "1.0.0"
    cli(ctx, "migrate", package, "-o", newer, error="E_ARG")
    public = newer / "interface.vul"
    public.write_text(PUBLIC + "QUERY(extra, bool);\n")
    report = cli(ctx, "compat", newer, "--against", package, *bindings)
    assert report["compatible"] and report["suggested_version"] == "1.1.0"
    public.write_text(PUBLIC.replace("handshake=true", "handshake=false").replace("NORMAL, FAST", "NORMAL"))
    report = cli(ctx, "compat", newer, "--against", package, error="breaking")
    assert not report["compatible"] and report["suggested_bump"] == "major"
    assert {item["path"] for item in report["changes"]} >= {"schema.MODE.options", "spec.services.push"}
    public.write_text(PUBLIC)
    manifest = newer / "manifest.json"
    narrowed = json.loads(manifest.read_text())
    narrowed["implementations"][0]["when"] = "N >= 4"
    manifest.write_text(json.dumps(narrowed))
    report = cli(ctx, "compat", newer, "--against", package, "--backend", "sim", error="E_PROVIDER")
    assert report["changes"][-1]["path"] == "provider"
    library = ctx.root / "example-component"
    old = library / "StepCounter"
    step = work / "Step"
    result = cli(ctx, "migrate", "StepCounter", "-C", library, "-o", step)
    assert result["legacy"] and cli(ctx, "compat", step, "--against", old)["compatible"]
    for step_value, rule in [(0, "simulation_0"), (3, "simulation_1")]:
        assert cli(ctx, "explain", step, "--param", f"STEP={step_value}")["provider"] == rule
    if ctx.lite:
        return
    archive = work / "OffsetRelay.vulcomp"
    cli(ctx, "pack", library / "OffsetRelay", "-o", archive)
    relay = work / "Relay"
    cli(ctx, "migrate", archive, "-o", relay)
    for backend in ("sim", "rtl"):
        assert not cli(ctx, "ide", relay, "--backend", backend)["diagnostics"]
    header = relay / "header.uh"
    header.write_text(header.read_text().replace("value", "renamed"))
    report = cli(ctx, "compat", relay, "--against", archive, error="breaking")
    assert "type_table.OffsetRelayWord" in {item["path"] for item in report["changes"]}


def check_dev(ctx):
    work = ctx.tmp / "dev"
    work.mkdir()
    package = _fixture(work)
    header = ctx.root / "example/component_v1/typed_fifo/header.uh"
    bindings = ["--header", header, "--param", "N=PAYLOAD_BITS+5", "--type", "T=DispatchOp", "--option", "MODE=FAST"]
    _check_sdk(ctx, work, package, bindings)
    _check_objects(ctx, work, package, bindings)
    _check_ide(ctx, work, package, bindings)
    _check_versions(ctx, work, package, bindings)
