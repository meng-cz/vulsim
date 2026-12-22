"""Generate a balanced unsigned reduction with exactly L register boundaries."""
from vulcomp_sdk import (
    Module, Spec, VulAssign, VulExpr, VulModule, VulQueryImpl, VulRegister,
    VulServiceImpl, VulTick, VulVar, generate,
)


def stages(lanes, latency):
    levels = (lanes - 1).bit_length()
    if latency == 0:
        yield levels
        return
    # Spread cuts over the tree. Extra cuts simply pipeline the final sum.
    cuts = min(levels, latency)
    for i in range(cuts):
        yield ((i + 1) * levels + cuts - 1) // cuts
    for _ in range(latency - cuts):
        yield levels


def tree(values, valid, width, latency, add, register):
    """Share the topology across backends, including odd tails and empty stages."""
    level = 0
    for stage, end in enumerate(stages(len(values), latency)):
        while level < end:
            level += 1
            values = [add(stage, f"s{level}_{i // 2}", width + level, values[i:i + 2])
                      for i in range(0, len(values), 2)]
        if latency:
            valid = register(stage, f"valid{stage}", 1, valid, flag=True)
            values = [register(stage, f"d{stage}_{i}", width + level, value)
                      for i, value in enumerate(values)]
    result, = values
    return valid, result


def vul_tree(n, width, latency):
    body = VulModule()
    reduce_body, tick_body = [], []

    def statements(stage):
        return reduce_body if stage == 0 else tick_body

    def add(stage, name, bits, pair):
        # Widen before addition. An unpaired last word needs the same extension.
        word = f"Int<{bits}>"
        widen = VulExpr(word).call
        total = widen(pair[0])
        if len(pair) == 2:
            total = total + widen(pair[1])
        statements(stage).append(VulVar(name, word, total))
        return VulExpr(name)

    def register(stage, name, bits, value, *, flag=False):
        # A launch overrides the idle update on the first valid register.
        idle = flag and stage == 0
        reg = VulRegister(name, "bool" if flag else f"Int<{bits}>", ports=2 if idle else None)
        body.append(reg)
        if idle:
            tick_body.append(reg.setnext(False, port=1))
        statements(stage).append(reg.setnext(value, port=0))
        return reg.get()

    lanes = [VulExpr("inputs").at((i + 1) * width - 1, i * width) for i in range(n)]
    valid, result = tree(lanes, True, width, latency, add, register)
    if not latency:
        reduce_body.append(VulAssign("value", result))
    body.append(VulServiceImpl("reduce", reduce_body))
    if latency:
        body.extend([VulTick(tick_body), VulQueryImpl("valid", valid), VulQueryImpl("sum", result)])
    return body


def sv_tree(n, width, latency, top):
    outputs = (f"output logic valid__query__, output logic [{width+(n-1).bit_length()-1}:0] sum__query__"
               if latency else f"output logic [{width+(n-1).bit_length()-1}:0] reduce_value__")
    declarations = [f"""`timescale 1ns/1ps
module {top}(
    input logic clk, rstn, reduce__vld__,
    input logic [{n*width-1}:0] reduce_inputs__,
    {outputs}
);"""]
    clocked, reset = [], []

    def add(stage, name, bits, pair):
        rhs = " + ".join(f"{bits}'({value})" for value in pair)
        declarations.append(f"wire [{bits-1}:0] {name} = {rhs};")
        return name

    def register(stage, name, bits, value, *, flag=False):
        declarations.append(f"logic [{bits-1}:0] {name};")
        clocked.append(f"    {name} <= {value};")
        reset.append(f"    {name} <= '0;")
        return name

    lanes = [f"reduce_inputs__[{i*width} +: {width}]" for i in range(n)]
    valid, result = tree(lanes, "reduce__vld__", width, latency, add, register)
    if latency:
        declarations += ["always_ff @(posedge clk) begin", "if (!rstn) begin",
                         *reset, "end else begin", *clocked, "end", "end"]
        declarations += [f"assign valid__query__ = {valid};",
                         f"assign sum__query__ = {result};"]
    else:
        declarations.append(f"assign reduce_value__ = {result};")
    declarations.append("endmodule")
    return "\n".join(declarations) + "\n"


@generate
def build(spec: Spec, module: Module) -> VulModule | None:
    n, width, latency = spec.integer("N"), spec.type("T").width, spec.integer("L")
    if spec.provider != "sv":
        return vul_tree(n, width, latency)
    module.emit_sv(sv_tree(n, width, latency, spec.module))
