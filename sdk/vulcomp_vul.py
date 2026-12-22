"""Ordered VUL source objects. This layer does no I/O and never evaluates VUL.

Expressions are lowered as they are composed. Declarations remain distinct
from executable statements, and the VUL frontend owns type/scope resolution.
"""
from __future__ import annotations

from abc import ABC, abstractmethod
from collections.abc import Iterable, Iterator, Mapping, Sequence
from dataclasses import dataclass, field
import json
import re
from textwrap import indent
from typing import ClassVar, Protocol

__all__ = [
    "VulExpr", "VulValue", "VulStatement", "VulBody", "VulVar", "VulAssign", "VulReturn", "VulIf",
    "VulNode", "VulDeclaration", "VulInterface", "VulArg", "VulResp", "VulRequest", "VulService",
    "VulQuery", "VulAsyncEnq", "VulAsyncDeq", "VulDerived", "VulExportValue", "VulExportType",
    "VulRequire", "VulWhen", "VulServiceImpl", "VulQueryImpl", "VulTick", "VulRegister", "VulBram",
    "VulChild", "VulUseChildService", "VulUseChildQuery", "VulConnect",
]


def _name(text: str) -> str:
    if not isinstance(text, str) or not re.fullmatch(r"[A-Za-z_]\w*", text, re.ASCII):
        raise ValueError(f"invalid identifier {text!r}")
    return text


def _text(value: str) -> str:
    if not isinstance(value, str) or not value.strip():
        raise ValueError(f"expected non-empty VUL text, got {value!r}")
    return value


def _expr(value: VulValue) -> str:
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, (VulExpr, int)):
        return str(value)
    return _text(value)


def _positive(value: VulValue, label: str) -> str:
    if isinstance(value, bool) or (isinstance(value, int) and value <= 0):
        raise ValueError(f"{label} expects a positive length or expression")
    return _expr(value)


def _dims(dims: Sequence[VulValue]) -> list[str]:
    if isinstance(dims, str):
        raise ValueError("dims expects a sequence of positive lengths or expressions")
    sizes = [_positive(n, "dims") for n in dims]
    return ["dims=[" + ", ".join(sizes) + "]"] if sizes else []


@dataclass(frozen=True)
class VulExpr:
    """A VUL expression, e.g. a reference to a transaction input or a function."""

    text: str

    def __post_init__(self) -> None:
        _text(self.text)

    def __str__(self) -> str:
        return self.text

    def __bool__(self) -> bool:
        raise TypeError("a VUL expression cannot be evaluated as a Python condition")

    def __add__(self, other: VulValue) -> VulExpr:
        return VulExpr(f"(({self}) + ({_expr(other)}))")

    def __sub__(self, other: VulValue) -> VulExpr:
        return VulExpr(f"(({self}) - ({_expr(other)}))")

    def __mul__(self, other: VulValue) -> VulExpr:
        return VulExpr(f"(({self}) * ({_expr(other)}))")

    def __radd__(self, other: VulValue) -> VulExpr:
        return VulExpr(_expr(other)) + self

    def __rsub__(self, other: VulValue) -> VulExpr:
        return VulExpr(_expr(other)) - self

    def __rmul__(self, other: VulValue) -> VulExpr:
        return VulExpr(_expr(other)) * self

    def call(self, *args: VulValue, template: Sequence[VulValue] = ()) -> VulExpr:
        suffix = "<" + ", ".join(map(_expr, template)) + ">" if template else ""
        return VulExpr(f"{self}{suffix}(" + ", ".join(map(_expr, args)) + ")")

    def at(self, high: VulValue, low: VulValue | None = None) -> VulExpr:
        return VulExpr(f"({self}).at").call(template=(high,) if low is None else (high, low))


VulValue = str | int | bool | VulExpr


class _Source(ABC):
    @abstractmethod
    def render(self) -> str:
        """Lower this object to deterministic VUL source."""

    def __str__(self) -> str:
        return self.render()


class VulStatement(_Source):
    """A statement inside a service, query or tick body."""


VulBody = str | VulStatement | VulExpr | Sequence[str | VulStatement | VulExpr]


def _body(body: VulBody) -> str:
    if isinstance(body, str):
        return body
    if isinstance(body, VulStatement):
        return body.render()
    if isinstance(body, VulExpr):
        return f"{body};"
    if not isinstance(body, Sequence):
        raise TypeError(f"expected a VUL body, got {type(body).__name__}")
    return "\n".join(_body(stmt) for stmt in body)


def _block(header: str, body: VulBody) -> str:
    return header + " {\n" + indent(_body(body), "    ") + "\n}"


@dataclass(frozen=True)
class VulVar(VulStatement):
    name: str
    type: str
    value: VulValue | None = None

    def render(self) -> str:
        suffix = "" if self.value is None else " = " + _expr(self.value)
        return f"{_text(self.type)} {_name(self.name)}{suffix};"


@dataclass(frozen=True)
class VulAssign(VulStatement):
    target: str | VulExpr
    value: VulValue

    def render(self) -> str:
        return f"{_expr(self.target)} = {_expr(self.value)};"


@dataclass(frozen=True)
class VulReturn(VulStatement):
    value: VulValue

    def render(self) -> str:
        return f"return {_expr(self.value)};"


@dataclass(frozen=True)
class VulIf(VulStatement):
    condition: VulValue
    then_body: VulBody
    else_body: VulBody = ()

    def render(self) -> str:
        result = _block(f"if ({_expr(self.condition)})", self.then_body)
        otherwise = _body(self.else_body)
        return result + " " + _block("else", otherwise) if otherwise else result


class VulNode(_Source):
    """One top-level module item."""


class VulDeclaration(VulNode):
    """One item allowed in a public interface."""


class VulInterface(_Source):
    """Collect ordered public declarations. Names may recur under separate WHENs."""

    def __init__(self, declarations: Iterable[VulDeclaration] = ()):
        self._items: list[VulDeclaration] = []
        self.extend(declarations)

    def append(self, declaration: VulDeclaration) -> None:
        if not isinstance(declaration, VulDeclaration):
            raise TypeError(f"expected a VUL interface declaration, got {type(declaration).__name__}")
        if isinstance(declaration, (VulQuery, VulService)) and declaration.body is not None:
            raise ValueError(f"interface declaration {declaration.name} cannot have a body")
        self._items.append(declaration)

    def extend(self, declarations: Iterable[VulDeclaration]) -> None:
        for declaration in tuple(declarations):
            self.append(declaration)

    def __iter__(self) -> Iterator[VulDeclaration]:
        return iter(self._items)

    def render(self) -> str:
        return "\n".join(item.render() for item in self)


@dataclass(frozen=True)
class VulRequire(VulDeclaration):
    condition: VulValue
    message: str

    def render(self) -> str:
        message = json.dumps(_text(self.message), ensure_ascii=False)
        return f"REQUIRE({_expr(self.condition)}, {message});"


@dataclass(frozen=True)
class VulDerived(VulDeclaration):
    name: str
    value: VulValue
    macro: ClassVar[str] = "DERIVED"

    def render(self) -> str:
        return f"{self.macro}({_name(self.name)}, {_expr(self.value)});"


class VulExportValue(VulDerived):
    macro = "EXPORT_VALUE"


@dataclass(frozen=True)
class VulExportType(VulDeclaration):
    name: str
    type: str

    def render(self) -> str:
        return f"EXPORT_TYPE({_name(self.name)}, {_text(self.type)});"


@dataclass(frozen=True)
class VulWhen(VulDeclaration):
    condition: VulValue
    declarations: Sequence[VulDeclaration] | VulInterface

    def render(self) -> str:
        return _block(f"WHEN({_expr(self.condition)})", VulInterface(self.declarations).render())


@dataclass(frozen=True)
class VulQuery(VulDeclaration):
    name: str
    type: str
    debug: bool = False
    body: VulBody | None = None

    def render(self) -> str:
        if not isinstance(self.debug, bool):
            raise TypeError("query debug must be a bool")
        debug = ", debug=true" if self.debug else ""
        header = f"QUERY({_name(self.name)}, {_text(self.type)}{debug})"
        return header + ";" if self.body is None else _block(header, self.body)


class _Argument(Protocol):
    # Both source arguments and the frozen SDK Argument implement this contract.
    @property
    def name(self) -> str: ...

    def declaration(self) -> str: ...


@dataclass(frozen=True)
class VulArg:
    name: str
    type: str
    direction: ClassVar[str] = "ARG"

    def declaration(self) -> str:
        return f"{self.direction}({_text(self.type)}) {_name(self.name)}"


class VulResp(VulArg):
    direction = "RESP"


def _arguments(arguments: Sequence[_Argument]) -> list[str]:
    result = []
    seen: set[str] = set()
    for arg in arguments:
        if not hasattr(arg, "declaration") or not hasattr(arg, "name"):
            raise TypeError("expected VulArg, VulResp or a frozen Argument")
        name = _name(arg.name)
        if name in seen:
            raise ValueError(f"duplicate transaction argument {name}")
        seen.add(name)
        result.append(arg.declaration())
    return result


@dataclass(frozen=True)
class _Transaction(VulDeclaration):
    name: str
    arguments: Sequence[_Argument] = ()
    handshake: bool = False
    dims: Sequence[VulValue] = ()

    def _attributes(self) -> list[str]:
        if not isinstance(self.handshake, bool):
            raise TypeError("transaction handshake must be a bool")
        return [_name(self.name), *(["handshake=true"] if self.handshake else []), *_dims(self.dims)]


class VulRequest(_Transaction):
    def render(self) -> str:
        return "REQUEST(" + ", ".join(self._attributes() + _arguments(self.arguments)) + ");"


@dataclass(frozen=True)
class VulService(_Transaction):
    priority: VulValue | None = None
    body: VulBody | None = None
    ready: VulValue | None = None

    def render(self) -> str:
        args = self._attributes()
        if self.priority is not None:
            args.append("priority=" + _expr(self.priority))
        if self.body is not None and self.handshake and self.ready is None:
            raise ValueError(f"service {self.name}: handshake requires ready in the implementation")
        if self.ready is not None:
            if self.body is None:
                raise ValueError(f"service {self.name}: ready belongs to the implementation")
            args.append("ready=" + _expr(self.ready))
        header = "SERVICE(" + ", ".join(args + _arguments(self.arguments)) + ")"
        return header + ";" if self.body is None else _block(header, self.body)


@dataclass(frozen=True)
class _AsyncPort(VulDeclaration):
    name: str
    type: str | None = None
    width: VulValue | None = None
    macro: ClassVar[str]

    def render(self) -> str:
        args = [_name(self.name)]
        if self.type is not None:
            args.append("type=" + _text(self.type))
        if self.width is not None:
            args.append("width=" + _positive(self.width, "width"))
        return self.macro + "(" + ", ".join(args) + ");"


class VulAsyncEnq(_AsyncPort):
    macro = "ASYNCENQ"


class VulAsyncDeq(_AsyncPort):
    macro = "ASYNCDEQ"


@dataclass(frozen=True)
class VulServiceImpl(VulNode):
    name: str
    body: VulBody
    ready: VulValue | None = None

    def render(self) -> str:
        ready = "" if self.ready is None else ", ready=" + _expr(self.ready)
        return _block(f"SERVICE_IMPL({_name(self.name)}{ready})", self.body)


@dataclass(frozen=True)
class VulQueryImpl(VulNode):
    name: str
    expression: VulValue | None = None
    body: VulBody | None = None

    def render(self) -> str:
        if (self.expression is None) == (self.body is None):
            raise ValueError(f"query {self.name}: provide exactly one of expression or body")
        header = f"QUERY_IMPL({_name(self.name)})"
        if self.body is not None:
            return _block(header, self.body)
        assert self.expression is not None
        return f"{header} {{ return {_expr(self.expression)}; }}"


@dataclass(frozen=True)
class VulTick(VulNode):
    body: VulBody

    def render(self) -> str:
        return _block("TICK_IMPL()", self.body)


@dataclass(frozen=True)
class VulRegister(VulNode):
    name: str
    type: str
    ports: VulValue | None = None
    reset: VulValue | None = None
    dims: Sequence[VulValue] = ()

    def render(self) -> str:
        args = [_name(self.name), _text(self.type), *_dims(self.dims)]
        if self.ports is not None:
            args.append("ports=" + _positive(self.ports, "ports"))
        suffix = ";" if self.reset is None else f" {{ {self.name} = {_expr(self.reset)}; }}"
        return "REGISTER(" + ", ".join(args) + ")" + suffix

    def get(self) -> VulExpr:
        return VulExpr(f"{_name(self.name)}.get()")

    def setnext(self, value: VulValue, port: VulValue | None = None) -> VulExpr:
        return VulExpr(f"{_name(self.name)}.setnext").call(value, template=() if port is None else (port,))


@dataclass(frozen=True)
class VulBram(VulNode):
    name: str
    type: str
    size: VulValue
    read_ports: VulValue | None = None
    write_ports: VulValue | None = None
    mode: str | None = None

    def render(self) -> str:
        args = [_name(self.name), _text(self.type), _positive(self.size, "size")]
        for key, value in (("read_ports", self.read_ports), ("write_ports", self.write_ports)):
            if value is not None:
                args.append(f"{key}={_positive(value, key)}")
        if self.mode is not None:
            args.append("mode=" + _name(self.mode))
        return "BRAM(" + ", ".join(args) + ");"


@dataclass(frozen=True)
class VulChild(VulNode):
    template: str
    name: str
    parameters: Mapping[str, VulValue] = field(default_factory=dict)
    types: Mapping[str, str] = field(default_factory=dict)
    options: Mapping[str, str] = field(default_factory=dict)
    dims: Sequence[VulValue] = ()
    arguments: Sequence[str] = ()

    def render(self) -> str:
        args = [_name(self.template), _name(self.name), *_dims(self.dims), *self.arguments]
        seen: set[str] = set()
        for kind, bindings in (("PARAM", self.parameters), ("TYPE", self.types), ("OPTION", self.options)):
            for key, value in bindings.items():
                if key in seen:
                    raise ValueError(f"duplicate child binding {key}")
                seen.add(key)
                args.append(f"{kind}({_name(key)})={_expr(value)}")
        return "CHILD_INSTANCE(" + ", ".join(args) + ");"


@dataclass(frozen=True)
class VulUseChildService(VulNode):
    child: str
    port: str
    alias: str
    arguments: Sequence[_Argument] = ()
    dims: Sequence[VulValue] = ()

    def render(self) -> str:
        args = [_text(self.child), _name(self.port), _name(self.alias), *_dims(self.dims)]
        return "USE_CHILD_SERVICE(" + ", ".join(args + _arguments(self.arguments)) + ");"


@dataclass(frozen=True)
class VulUseChildQuery(VulNode):
    child: str
    port: str
    alias: str
    type: str
    dims: Sequence[VulValue] = ()

    def render(self) -> str:
        args = [_text(self.child), _name(self.port), _name(self.alias), _text(self.type), *_dims(self.dims)]
        return "USE_CHILD_QUERY(" + ", ".join(args) + ");"


@dataclass(frozen=True)
class VulConnect(VulNode):
    macro: str
    arguments: Sequence[str]

    def render(self) -> str:
        if not _name(self.macro).startswith(("CONNECT_", "USE_CHILD_")):
            raise ValueError("expected CONNECT_* or USE_CHILD_*")
        return self.macro + "(" + ", ".join(map(_text, self.arguments)) + ");"
