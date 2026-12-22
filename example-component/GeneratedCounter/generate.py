"""File protocol example. Public pin names depend on the requested lookahead."""
from vulcomp_sdk import (
    Module, Spec, VulInterface, VulModule, VulQuery, VulQueryImpl,
    VulRegister, VulRequire, VulTick, describe, generate,
)


@describe
def interface(spec: Spec) -> VulInterface:
    result = VulInterface([
        VulRequire("STEP >= 0 && STEP <= 4294967295", "STEP must fit uint32_t"),
        VulRequire("BIAS >= 0 && BIAS <= 4294967295", "BIAS must fit uint32_t"),
        VulRequire("LOOKAHEAD >= 0 && LOOKAHEAD <= 16", "LOOKAHEAD must be in [0, 16]"),
        VulQuery(name="count", type="uint32_t"),
    ])
    # Bound the work even for a configuration that will fail REQUIRE.
    extra = min(16, spec.integer("LOOKAHEAD"))
    for i in range(1, extra + 1):
        result.append(VulQuery(name=f"ahead{i}", type="uint32_t"))
    return result


@generate
def implementation(spec: Spec, module: Module) -> VulModule | None:
    assert spec.target is not None
    step = spec.integer("STEP")
    bias = spec.integer("BIAS")
    # Read the authoritative public pins back from the frozen interface.
    offsets = {}
    for name in spec.queries:
        distance = 0 if name == "count" else int(name.removeprefix("ahead"))
        offsets[name] = (step * distance) & 0xffffffff

    if spec.target.backend == "sim":
        value = VulRegister("value", "uint32_t", reset=bias)
        body = VulModule([value, VulTick([value.setnext(value.get() + step)])])
        for name, offset in offsets.items():
            body.append(VulQueryImpl(name, value.get() + offset))
        return body

    pins = ",\n    ".join(f"output logic [31:0] {name}__query__" for name in offsets)
    sv = [
        "`timescale 1ns/1ps",
        f"module {spec.module}(input logic clk, rstn,\n    {pins});",
        "    logic [31:0] value;",
        "    always_ff @(posedge clk)",
        f"        value <= !rstn ? 32'd{bias} : value + 32'd{step};"
    ]
    for name, offset in offsets.items():
        sv.append(f"    assign {name}__query__ = value + 32'd{offset};")
    module.emit_sv("\n".join([*sv, "endmodule", ""]))
