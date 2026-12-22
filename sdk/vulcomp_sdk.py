"""VUL component file protocol v1. No parser, process or file I/O on import."""

from __future__ import annotations

import argparse
from collections.abc import Callable, Iterable, Iterator, Mapping, Sequence
from dataclasses import asdict, dataclass, field
import inspect
import json
from pathlib import Path
import re
import sys
from typing import Any, ClassVar, Literal, TypeVar, cast


# The installed tool adds sdk/ directly to PYTHONPATH. Also allow authors
# to import sdk.vulcomp_sdk from a source checkout. Re-export the source API.
if __package__:
    from .vulcomp_vul import *
    from .vulcomp_vul import _name
else:
    from vulcomp_vul import *
    from vulcomp_vul import _name


PROTOCOL_VERSION = 1
Scalar = int | bool | str
Files = Mapping[str, str | bytes]
Json = dict[str, Any]
_T = TypeVar("_T")


def _lookup(mapping: Mapping[str, _T], key: str, kind: str) -> _T:
    if key not in mapping:
        raise KeyError(f"unknown {kind} {key!r}, available: {', '.join(mapping) or '(none)'}")
    return mapping[key]


class _Record(Mapping[str, Any]):
    """Old callbacks use field["offset"], new callbacks can use field.offset."""

    __dataclass_fields__: ClassVar[dict[str, Any]]

    def __getitem__(self, key: str) -> Any:
        if key not in self.__dataclass_fields__:
            raise KeyError(key)
        value = getattr(self, key)
        return list(value) if isinstance(value, tuple) else value

    def __iter__(self) -> Iterator[str]:
        return iter(self.__dataclass_fields__)

    def __len__(self) -> int:
        return len(self.__dataclass_fields__)


@dataclass(frozen=True)
class Target:
    backend: Literal["sim", "rtl"]
    route: Literal["native", "circt"] = "native"
    vendor: str = "generic"
    family: str = "generic"
    release: bool = False

    def __post_init__(self) -> None:
        if self.backend not in ("sim", "rtl") or self.route not in ("native", "circt"):
            raise ValueError("target requires sim or rtl, route native or circt")
        if self.backend == "sim" and self.route == "circt":
            raise ValueError("circt requires the rtl backend")


@dataclass(frozen=True)
class Parameter:
    name: str
    kind: Literal["int", "bool", "type", "option"]
    default: str
    required: bool
    options: tuple[str, ...]


@dataclass(frozen=True)
class Field(_Record):
    name: str
    type: str
    offset: int
    width: int
    dimensions: tuple[int, ...] = ()


@dataclass(frozen=True)
class EnumValue(_Record):
    name: str
    value: int


@dataclass(frozen=True)
class Layout:
    name: str
    kind: Literal["integer", "enum", "struct", "alias"]
    width: int
    signed: bool
    fields: tuple[Field, ...] = ()
    values: tuple[EnumValue, ...] = ()
    element: str | None = None
    dimensions: tuple[int, ...] = ()

    @classmethod
    def parse(cls, data: Json) -> "Layout":
        members = tuple(Field(x["name"], x["type"], x["offset"], x["width"],
                              tuple(x.get("dimensions", ()))) for x in data.get("fields", ()))
        values = tuple(EnumValue(x["name"], x["value"]) for x in data.get("values", ()))
        return cls(data["name"], data["kind"], data["width"], data["signed"],
                   members, values, data.get("element"), tuple(data.get("dimensions", ())))

    def field(self, name: str) -> Field:
        return _lookup({x.name: x for x in self.fields}, name, f"field of {self.name}")


@dataclass(frozen=True)
class Argument:
    name: str
    type: str
    width: int
    direction: Literal["ARG", "RESP"]

    def declaration(self) -> str:
        return f"{self.direction}({self.type}) {self.name}"


@dataclass(frozen=True)
class Transaction:
    name: str
    handshake: bool
    dimensions: tuple[int, ...]
    arguments: tuple[Argument, ...]
    priority: int | None = None

    @classmethod
    def parse(cls, data: Json) -> "Transaction":
        return cls(data["name"], data["handshake"], tuple(data["dimensions"]),
                   tuple(Argument(**a) for a in data["arguments"]), data.get("priority"))


@dataclass(frozen=True)
class Query:
    name: str
    type: str
    width: int
    debug: bool = False


@dataclass(frozen=True)
class AsyncPort:
    name: str
    direction: Literal["enq", "deq"]
    type: str
    width: int
    element_width: int | None = None


@dataclass(frozen=True)
class Dependencies:
    """Scheduling contract of an external model. Names are public ports."""

    calls: Mapping[str, Sequence[str]] = field(default_factory=dict)
    combinational: Mapping[str, Sequence[str]] = field(default_factory=dict)
    state: Literal["committed"] = "committed"


InterfaceSource = str | VulInterface | VulDeclaration | Sequence[VulDeclaration]


@dataclass(frozen=True)
class Description:
    interface: InterfaceSource
    constraints: tuple[tuple[bool, str], ...] = ()


class Spec:
    """Typed, normalized request. request and interface expose the v1 JSON."""

    def __init__(self, request: Json):
        self.request = request
        self.component: str = request["component"]
        self.module: str | None = request.get("module")
        self.provider: str | None = request.get("provider")
        self.target: Target | None = Target(**request["target"]) if "target" in request else None
        self.schema = {p["name"]: Parameter(p["name"], p["kind"], p["default"], p["required"],
                                             tuple(p["options"])) for p in request.get("schema", ())}
        self.interface: Json = request.get("spec", {})
        self.parameters: Mapping[str, int | bool] = request["parameters"]
        self.options: Mapping[str, str] = request.get("options", {})
        self.derived: Mapping[str, int | bool] = request.get("derived", {})
        exports = request.get("exports", {})
        self.exported_values: Mapping[str, int | bool] = exports.get("values", {})
        self.types = {k: Layout.parse(v) for k, v in request["types"].items()}
        self.exported_types = {k: Layout.parse(v) for k, v in exports.get("types", {}).items()}
        self.type_table = {k: Layout.parse(v) for k, v in request.get("type_table", {}).items()}
        self.services = {s["name"]: Transaction.parse(s) for s in self.interface.get("services", ())}
        self.requests = {s["name"]: Transaction.parse(s) for s in self.interface.get("requests", ())}
        self.queries = {q["name"]: Query(**q) for q in self.interface.get("queries", ())}
        self.async_ports = {p["name"]: AsyncPort(**p) for p in self.interface.get("async_ports", ())}

    @classmethod
    def from_preview(cls, preview: Json, *, target: Target | None = None,
                     provider: str | None = None) -> "Spec":
        """Make a local generate fixture from vulcomp inspect/explain JSON.

        A real request preserves the compiler-assigned module name. For a
        preview, use a clearly labelled fixture name with a stable suffix.
        """
        if not preview.get("complete") or preview["spec"].get("incomplete"):
            raise ValueError("a complete inspect or explain preview is required")
        request = {k: preview[k] for k in ("component", "version", "semantic_key", "parameters", "types",
                                           "type_table", "options", "derived", "exports", "spec")}
        target = target or Target(**preview["target"])
        request.update(protocol_version=PROTOCOL_VERSION, operation="generate", target=asdict(target),
                       provider=provider or preview.get("provider", "debug"),
                       module=preview["component"] + "_debug_" + preview["semantic_key"])
        return cls(request)

    def type(self, name: str) -> Layout:
        """Look up a type parameter, exported type, or referenced type."""
        for group in (self.types, self.exported_types, self.type_table):
            if name in group:
                return group[name]
        return _lookup({**self.type_table, **self.exported_types, **self.types}, name, "type")

    def value(self, name: str) -> Scalar:
        for group in (self.parameters, self.options, self.derived, self.exported_values):
            if name in group:
                return group[name]
        return _lookup({**self.parameters, **self.options, **self.derived, **self.exported_values},
                       name, "parameter, option or derived/exported value")

    def integer(self, name: str) -> int:
        value = self.value(name)
        if type(value) is not int:
            raise TypeError(f"{name} expects an integer, got {value!r}")
        return value

    def boolean(self, name: str) -> bool:
        value = self.value(name)
        if type(value) is not bool:
            raise TypeError(f"{name} expects a boolean, got {value!r}")
        return value

    def option(self, name: str) -> str:
        return _lookup(self.options, name, "option")


def _render_item(node: VulNode, spec: Spec | None) -> str:
    # Public implementations inherit exactly the active interface. A standalone
    # private module defines its own signatures, never those of its parent.
    if spec is not None:
        if isinstance(node, VulServiceImpl):
            port = _lookup(spec.services, node.name, "service")
            if port.handshake != (node.ready is not None):
                raise ValueError(f"service {node.name}: ready is required exactly for handshake services")
        elif isinstance(node, VulQueryImpl):
            _lookup(spec.queries, node.name, "query")
    return node.render()


class VulModule:
    """A VUL implementation independent of a request or output directory."""

    def __init__(self, items: Iterable[VulNode] = (), *,
                 private_modules: Mapping[str, VulModule | str | bytes] | None = None,
                 files: Files | None = None):
        self._items: list[VulNode] = []
        self.extend(items)
        self.private_modules = dict(private_modules or {})
        self.files = dict(files or {})

    def append(self, item: VulNode) -> None:
        if not isinstance(item, VulNode):
            raise TypeError(f"expected a VUL module item, got {type(item).__name__}")
        self._items.append(item)

    def extend(self, items: Iterable[VulNode]) -> None:
        for item in tuple(items):
            self.append(item)

    def __iter__(self) -> Iterator[VulNode]:
        return iter(self._items)

    def render(self, spec: Spec | None = None) -> str:
        return "\n".join(_render_item(item, spec) for item in self)

    def __str__(self) -> str:
        return self.render()


class Module:
    """A VUL source builder plus file-protocol emitters for all three artifact kinds."""

    def __init__(self, spec: Spec, output: Path):
        self.spec = spec
        self.output = Path(output)
        self.lines: list[str] = []
        self.result: Json | None = None

    def append(self, item: VulNode) -> None:
        if self.result is not None:
            raise ValueError("cannot change a module after emission")
        if not isinstance(item, VulNode):
            raise TypeError(f"expected a VUL module item, got {type(item).__name__}")
        self.lines.append(_render_item(item, self.spec))

    def extend(self, items: Iterable[VulNode]) -> None:
        for item in items:
            self.append(item)

    def child(self, template: str, name: str, *arguments: str,
              parameters: Mapping[str, VulValue] | None = None,
              types: Mapping[str, str] | None = None, options: Mapping[str, str] | None = None,
              dims: Sequence[VulValue] = ()) -> None:
        self.append(VulChild(template, name, parameters=parameters or {}, types=types or {},
                             options=options or {}, dims=dims, arguments=arguments))

    def register(self, name: str, type: str, *, dims: Sequence[VulValue] = (),
                 ports: VulValue | None = None, reset: VulValue | None = None) -> None:
        self.append(VulRegister(name, type, ports=ports, reset=reset, dims=dims))

    def service(self, name: str, body: VulBody, *, ready: VulValue | None = None) -> None:
        self.append(VulServiceImpl(name, body, ready))

    def query(self, name: str, expression: VulValue) -> None:
        self.append(VulQueryImpl(name, expression))

    def tick(self, body: VulBody) -> None:
        self.append(VulTick(body))

    def connect(self, macro: str, *arguments: str) -> None:
        self.append(VulConnect(macro, arguments))

    def forward_service(self, service: str, child: str, port: str) -> None:
        _lookup(self.spec.services, service, "service")
        self.connect("CONNECT_S_CS", service, child, _name(port))

    def forward_request(self, child: str, port: str, request: str) -> None:
        _lookup(self.spec.requests, request, "request")
        self.connect("CONNECT_CR_R", child, _name(port), request)

    def _write(self, name: str, content: str | bytes) -> str:
        path = Path(name)
        if (not name or name == "." or path.is_absolute() or ".." in path.parts or str(path) != name
                or re.search(r'[\\:"\x00-\x1f\x7f]', name)):
            raise ValueError(f"invalid artifact path {name!r}")
        target = self.output / path
        target.parent.mkdir(exist_ok=True, parents=True)
        with target.open("xb") as stream:
            stream.write(content.encode("utf-8") if isinstance(content, str) else content)
        return name

    def _entry(self, suffix: str) -> str:
        if self.result is not None:
            raise ValueError("only one artifact per invocation")
        if not self.spec.module:
            raise ValueError("a generate request must have a module name")
        return _name(self.spec.module) + suffix

    def _emit(self, kind: str, entry: str, files: Files | None, **metadata: Any) -> None:
        resources = [self._write(name, content) for name, content in (files or {}).items()]
        self.result = dict(protocol_version=PROTOCOL_VERSION, kind=kind, entry=entry, files=resources, **metadata)

    def emit_vul(self, code: str | VulModule = "", *,
                 private_modules: Mapping[str, VulModule | str | bytes] | None = None,
                 files: Files | None = None) -> None:
        """Render the entry against its spec and private modules in their own scopes."""
        name = self._entry(".vul")
        if isinstance(code, VulModule):
            if (code.private_modules and private_modules) or (code.files and files):
                raise ValueError("supply each resource mapping on VulModule or emit_vul, not both")
            private_modules = code.private_modules or private_modules
            files = code.files or files
            code = code.render(self.spec)
        private: dict[str, str | bytes] = {}
        for path, source in (private_modules or {}).items():
            if isinstance(source, VulModule):
                if source.private_modules or source.files:
                    raise ValueError(f"declare resources of {path} on the top-level VulModule")
                source = source.render() + "\n"
            private[path] = source
        entry = self._write(name, "\n".join([*self.lines, code, ""]))
        for path, content in private.items():
            self._write(path, content)
        self._emit("vul", entry, files, private_modules=list(private))

    def emit_sv(self, code: str, *, sources: Files | None = None, files: Files | None = None,
                parameters: Mapping[str, Scalar] | None = None, ports: Mapping[str, str] | None = None,
                dependencies: Dependencies | Json | None = None) -> None:
        """Emit helper units in insertion order before the entry module."""
        entry = self._write(self._entry(".sv"), code)
        units = [self._write(name, text) for name, text in (sources or {}).items()]
        meta = {} if dependencies is None else {"dependencies": _summary(dependencies)}
        self._emit("sv", entry, files, module=self.spec.module, sources=[*units, entry],
                   parameters=dict(parameters or {}), ports=dict(ports or {}), **meta)

    def emit_cpp_model(self, header: str, class_name: str, dependencies: Dependencies | Json, *,
                       files: Files | None = None, methods: Mapping[str, str] | None = None,
                       arbitration: Mapping[str, str] | None = None) -> None:
        """Emit a model. Use top-level includes and unqualified local symbols."""
        entry = self._write(self._entry(".hpp"), header)
        meta = {"class": _name(class_name), "dependencies": _summary(dependencies),
                "methods": dict(methods or {})}
        if arbitration is not None:
            meta["arbitration"] = dict(arbitration)
        self._emit("cpp_model", entry, files, **meta)


def _summary(summary: Dependencies | Json) -> Json:
    return asdict(summary) if isinstance(summary, Dependencies) else summary


Describe = Callable[[Spec], InterfaceSource | Description]
Generate = Callable[[Spec], VulModule] | Callable[[Spec, Module], VulModule | None]
_Describe = TypeVar("_Describe", bound=Describe)
_Generate = TypeVar("_Generate", bound=Generate)


def _render_interface(source: InterfaceSource) -> str:
    if isinstance(source, str):
        return source
    if isinstance(source, VulInterface):
        return source.render()
    if isinstance(source, VulDeclaration):
        return VulInterface([source]).render()
    if isinstance(source, Sequence):
        return VulInterface(source).render()
    raise TypeError("describe must return VulInterface, declarations, text or Description")


def _generate(spec: Spec, callback: Generate, module: Module) -> None:
    # Select the calling convention before execution. Never retry a callback
    # that raised TypeError inside the generator, which could duplicate effects.
    signature = inspect.signature(callback)
    try:
        signature.bind(spec, module)
    except TypeError:
        signature.bind(spec)
        result = cast(Callable[[Spec], VulModule], callback)(spec)
    else:
        result = cast(Callable[[Spec, Module], VulModule | None], callback)(spec, module)
    if result is not None:
        if not isinstance(result, VulModule):
            raise TypeError("generate must return VulModule or use one emit method")
        if module.result is not None:
            raise ValueError("generate cannot both emit and return a VulModule")
        module.emit_vul(result)


def run(spec: Spec, callback: Describe | Generate, output: Path) -> Json:
    """Invoke a callback in-process under a debugger or in a unit test.

    The destination follows protocol v1: a file for describe, a directory
    for generate. Do not overwrite an existing result.
    """
    output = Path(output)
    operation = spec.request["operation"]
    if type(spec.request["protocol_version"]) is not int or spec.request["protocol_version"] != PROTOCOL_VERSION:
        raise ValueError(f"expected VUL component protocol {PROTOCOL_VERSION}")
    if operation == "describe":
        description = cast(Describe, callback)(spec)
        if not isinstance(description, Description):
            description = Description(description)
        result = dict(protocol_version=PROTOCOL_VERSION, interface=_render_interface(description.interface),
                      constraints=[{"ok": ok, "message": msg} for ok, msg in description.constraints])
        output.parent.mkdir(exist_ok=True, parents=True)
    elif operation == "generate":
        output.mkdir(exist_ok=True, parents=True)
        module = Module(spec, output)
        _generate(spec, cast(Generate, callback), module)
        if module.result is None:
            raise ValueError("missing emit_vul, emit_sv or emit_cpp_model, or return a VulModule")
        output /= "result.json"
        result = module.result
    else:
        raise ValueError(f"unknown operation {operation!r}")
    with output.open("x", encoding="utf-8") as stream:
        json.dump(result, stream, ensure_ascii=False)
    return result


def _invoke(operation: str, callback: Describe | Generate) -> None:
    # Preserve the v1 script entry point while leaving imports, doctests,
    # notebooks and ordinary Python unit tests free of argparse side effects.
    if callback.__module__ != "__main__" or not any(x.split("=")[0] == "--input" for x in sys.argv[1:]):
        return
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    request = json.loads(args.input.read_text(encoding="utf-8"))
    if request["operation"] == operation:
        run(Spec(request), callback, args.output)


def describe(callback: _Describe) -> _Describe:
    """@describe callback(spec) returns a VulInterface, declarations, text or Description."""
    _invoke("describe", callback)
    return callback


def generate(callback: _Generate) -> _Generate:
    """@generate returns a VulModule from (spec) or emits an artifact via (spec, module)."""
    _invoke("generate", callback)
    return callback
