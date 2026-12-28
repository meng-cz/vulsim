"""Component drafts and runnable templates built on the vulcomp stub declaration tree."""
import copy
from dataclasses import dataclass, field
import json
import os
from pathlib import Path
import re
import tempfile

from vulcomp_stub import STATE, behavior, render, state_text


@dataclass
class Parameter:
    name: str = ""
    value: str = "0"


@dataclass
class Argument:
    name: str = ""
    type: str = "uint32_t"
    response: bool = False


@dataclass
class Port:
    kind: str
    name: str = ""
    type: str = "uint32_t"
    handshake: bool = False
    dimensions: str = ""
    priority: str = ""
    arguments: list[Argument] = field(default_factory=list)
    width: str = "1"


@dataclass
class Draft:
    module: str
    header: str = ""
    parameters: list[Parameter] = field(default_factory=list)
    ports: list[Port] = field(default_factory=list)
    rtl: bool = False


def _identifier(text):
    return re.fullmatch(r"[A-Za-z_]\w*", text, flags=re.ASCII) and not text.startswith("__vul_")


def _name(text, label):
    if not _identifier(text):
        raise ValueError(f"Invalid {label}: '{text}'")
    return text


def _field(text, label):
    if not text.strip() or any(token in text for token in (";", "{", "}", "\n", "\r", "//", "/*")):
        raise ValueError(f"Invalid {label}: '{text}'")
    return text


def _port(port):
    parts = [_name(port.name, "port name")]
    if port.kind in ("ASYNCENQ", "ASYNCDEQ"):
        if port.type:
            parts.append("type=" + _field(port.type, "async element type"))
        if port.width:
            parts.append("width=" + _field(port.width, "async width"))
    elif port.kind == "QUERY":
        parts.append(_field(port.type, "query return type"))
    elif port.kind in ("REQUEST", "SERVICE"):
        if port.handshake:
            parts.append("handshake=true")
        if port.dimensions:
            parts.append("dims=[" + _field(port.dimensions, "transaction dimensions") + "]")
        if port.priority:
            parts.append("priority=" + _field(port.priority, "service priority"))
        names = set()
        for arg in port.arguments:
            name = _name(arg.name, "transaction argument name")
            if name in names:
                raise ValueError(f"Duplicate argument '{name}' in {port.name}")
            names.add(name)
            direction = "RESP" if arg.response else "ARG"
            parts.append(f"{direction}({_field(arg.type, 'transaction argument type')}) {name}")
    else:
        raise ValueError(f"Invalid port kind: {port.kind}")
    return f"{port.kind}({', '.join(parts)});\n"


def preview(args, draft, core):
    """Validate a scratch package. Only rendered files belong to the update baseline."""
    name = _name(draft.module, "module name")
    lines = []
    for param in draft.parameters:
        key = _name(param.name, "parameter name")
        lines.append(f"PARAMETER({key}, {_field(param.value, 'parameter default')});\n")
    interface = "".join(lines + [_port(port) for port in draft.ports])
    manifest = {"format_version": 1, "module": name, "version": "1.0.0",
                "interface": "interface.vul", "interface_headers": ["header.uh"]}
    with tempfile.TemporaryDirectory(dir=args.work) as tmp:
        stage = Path(tmp)
        (stage / "header.uh").write_text(draft.header, encoding="utf-8")
        (stage / "interface.vul").write_text(interface, encoding="utf-8")
        (stage / "manifest.json").write_text(_manifest(manifest), encoding="utf-8")
        probe = copy.copy(args)
        probe.name = name
        probe.component = [str(stage.resolve())]
        description = core(probe, "preview-new")

    backends = ["sim", "rtl"] if draft.rtl else ["sim"]
    files = render(description, name, backends, active=True)
    baseline = state_text(name, backends, files, active=True)
    return {"manifest.json": files.pop("manifest.json"), "header.uh": draft.header,
            "interface.vul": interface, STATE: baseline, **files}


def _rename_new(stage, dest):
    # Path.rename() can replace an empty directory created after our existence
    # check. Linux renameat2 with RENAME_NOREPLACE makes the check atomic.
    try:
        import ctypes
        rename = ctypes.CDLL(None, use_errno=True).renameat2
    except (ImportError, AttributeError):
        raise OSError("Atomic package creation requires Python ctypes and Linux renameat2") from None
    at_fdcwd, no_replace = -100, 1
    if rename(at_fdcwd, os.fsencode(stage), at_fdcwd, os.fsencode(dest), no_replace):
        code = ctypes.get_errno()
        raise OSError(code, os.strerror(code), str(dest))


def publish(dest, files):
    """Publish exactly the approved preview on the destination filesystem."""
    if dest.exists() or dest.is_symlink():
        raise FileExistsError(f"Output directory already exists: {dest}")
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        stage = Path(tmp) / "package"
        for name, text in files.items():
            path = stage / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
        _rename_new(stage, dest)


INTERFACE = """TYPE_PARAMETER(T, {default});
EXPORT_TYPE(VulDataType, T);
SERVICE(push, ARG(T) data);
QUERY(output, T);
"""

BODIES = {"push": "value.setnext(data);", "output": "return value.get();"}
DRIVERS = {"output__query__": """    always_ff @(posedge clk) begin
        if (!rstn) output__query__ <= '0;
        else if (push__vld__) output__query__ <= push_data__;
    end"""}

MODEL = """#pragma once

template<class Spec>
struct {name}Model {{
    using T = typename Spec::T;
    T value{{}}, next{{}};

    void reset() {{ value = next = T{{}}; }}
    void push(const T &data) {{ next = data; }}
    T output() const {{ return value; }}
    void commit() {{ value = next; }}
}};
"""

GENERATOR = '''from vulcomp_sdk import Spec, VulModule, VulQueryImpl, VulRegister, VulServiceImpl, generate


@generate
def implementation(spec: Spec) -> VulModule:
    value = VulRegister("value", "T")
    return VulModule([
        value,
        VulServiceImpl("push", [value.setnext("data")]),
        VulQueryImpl("output", value.get()),
    ])
'''


HARNESS = """CHILD_INSTANCE({name}, dut);
EXPORT_TYPE(VulTestPayload, TYPEOF(dut, VulDataType));
SERVICE(push, ARG(VulTestPayload) data);
CONNECT_S_CS(push, dut, push);
USE_CHILD_QUERY(dut, output, read_value, VulTestPayload);
QUERY(value, VulTestPayload) {{ return read_value(); }}
"""

TEST = '''TOP("@top@");
REQUEST(push, ARG(TYPEOF(top, VulTestPayload)) data);
QUERY(value, TYPEOF(top, VulTestPayload));
SIMULATION() {
    using Word = decltype(value());
    const auto seed = vul_test::seed();
    const auto cycles = vul_test::cycles();
    sim_reset();
    for (uint64_t i = 0; i < cycles; ++i) {
        // Replace sample() here if your payload has application-specific invariants.
        const auto expected = vul_test::sample<Word>(seed, i);
        push(expected);
        sim_nextcycle();
        const auto actual = value();
        VUL_EXPECT_EQ(actual, expected);
        VUL_EVENT("top.dut.output", i + 1, actual);
    }
}
'''


def _manifest(data):
    return json.dumps(data, indent=2, ensure_ascii=False, sort_keys=True) + "\n"


def _files(description, name, template):
    backends = ["sim", "rtl"]
    manifest = description["manifest"].copy()
    if template == "dual":
        files = render(description, name, backends, active=True, bodies=BODIES, drivers=DRIVERS)
        sim = f"sim/{name}.vul"
        files[sim] = "REGISTER(value, T);\n" + files[sim]
        # Treat the example behavior as author code when declarations change.
        bases = render(description, name, backends, active=True)
        files[STATE] = state_text(name, backends, bases, active=True)
        return files
    if template == "cpp-model":
        files = render(description, name, ["rtl"], active=True, drivers=DRIVERS)
        manifest = json.loads(files["manifest.json"])
        path = f"sim/{name}.hpp"
        files[path] = MODEL.format(name=name)
        manifest["implementations"].insert(0, {
            "id": "sim", "kind": "cpp_model", "backend": ["sim"], "source": path,
            "class": name + "Model",
            "dependencies": {"calls": {}, "combinational": {}, "state": "committed"}})
    elif template == "generator":
        files = {"generate.py": GENERATOR}
        manifest["implementations"] = [{"id": "generated", "kind": "generator", "backend": backends,
                                        "source": "generate.py", "produces": ["vul"]}]
    else:
        files = {"behavior.vul": "REGISTER(value, T);\n" + behavior(description, BODIES)}
        if template == "shared":
            bases = {"behavior.vul": behavior(description)}
            files[STATE] = state_text(name, backends, bases, active=True, shared=True)
        manifest["implementations"] = [{"id": "shared", "kind": "vul", "backend": backends,
                                        "source": "behavior.vul"}]
    files["manifest.json"] = _manifest(manifest)
    return files


def create(args, core, Failure):
    name = args.name
    if not name or not _identifier(name):
        raise Failure("E_ARG", "new expects a VUL module name")
    dest = args.out or Path(name)
    single = args.single or dest.suffix == ".vul" or args.template == "single"
    if single and args.template not in (None, "single"):
        raise Failure("E_ARG", "--single and .vul paths require --template single")
    template = "single" if single else args.template or "shared"
    if single:
        if not args.out:
            dest = dest.with_suffix(".vul")
        if dest.stem != name or dest.suffix != ".vul":
            raise Failure("E_ARG", "single-file name must match the module")
    if dest.exists() or dest.is_symlink():
        raise Failure("E_ARG", f"output already exists: {dest}")
    if args.param or args.option or (args.type and (len(args.type) != 1 or not args.type[0].startswith("T="))):
        raise Failure("E_ARG", "new templates accept only --type T=<type>")
    default = args.type[0][2:] if args.type else "uint32_t"
    if any(token in default for token in (";", "{", "}", "\n", "\r", "//", "/*")):
        raise Failure("E_ARG", "expected --type T=<type>")
    interface = INTERFACE.format(default=default)
    dest.parent.mkdir(parents=True, exist_ok=True)
    # Parse in an isolated package before publishing any project file.
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        stage = Path(tmp) / name
        stage.mkdir()
        (stage / "interface.vul").write_text(interface)
        manifest = {"format_version": 1, "module": name, "version": "1.0.0",
                    "interface": "interface.vul", "test": "tests/Main.utb"}
        (stage / "manifest.json").write_text(_manifest(manifest))
        probe = copy.copy(args)
        probe.component = [str(stage.resolve())]
        probe.component_lib = []
        probe.type = []
        description = core(probe, "stub-declarations")
        files = _files(description, name, template)
        if single:
            with dest.open("x") as out:
                out.write("INTERFACE() {\n" + interface + "}\n\n" + files["behavior.vul"])
        else:
            top = "TestTop.vul" if name == "Top" else "Top.vul"
            files["tests/" + top] = HARNESS.format(name=name)
            files["tests/Main.utb"] = TEST.replace("@top@", top)
            for file, text in files.items():
                path = stage / file
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text)
            stage.rename(dest)
    return {"module": name, "template": template, "created": str(dest)}
