"""One reusable 1R1W private bank; the parent fans out offers and routes returns."""
from vulcomp_sdk import (
    Spec, VulArg, VulAssign, VulBram, VulChild, VulExpr, VulIf, VulModule,
    VulQuery, VulQueryImpl, VulRegister, VulReturn, VulService, VulServiceImpl,
    VulTick, VulUseChildQuery, VulUseChildService, VulVar, generate,
)


def slice_of(bus, i, bits):
    return VulExpr(bus).at(bits * (i + 1) - 1, bits * i)


def arbitrate(d, ports, turn, bank_bits, row_bits, payload):
    """Two fixed-priority scans, with and without masking below the cursor."""
    addr_bits = bank_bits + row_bits
    body = []
    for i in range(ports):
        body.extend([
            VulVar(f"{d}a{i}", f"Int<{addr_bits}>", slice_of(d + "a", i, addr_bits)),
            VulVar(f"{d}hit{i}", "bool", f"bool({d}v.at<{i}>()) && Int<{bank_bits}>({d}a{i}) == bank"),
        ])
    body.extend([VulVar(f"{d}found", "bool", False), VulVar(f"{d}wrapped", "bool", False)])
    for i in range(ports):
        body.extend([
            VulVar(f"{d}eligible{i}", "bool", f"{d}hit{i} && {turn.get()} <= {i}u"),
            VulVar(f"{d}first{i}", "bool", f"{d}eligible{i} && !{d}found"),
            VulVar(f"{d}fallback{i}", "bool", f"{d}hit{i} && !{d}wrapped"),
            VulAssign(f"{d}found", f"{d}found || {d}eligible{i}"),
            VulAssign(f"{d}wrapped", f"{d}wrapped || {d}hit{i}"),
        ])

    selected = VulExpr(f"{d}sel")
    body.append(VulVar(f"{d}sel", f"Int<{ports}>", 0))
    for i in range(ports):
        body.append(VulAssign(selected.at(i), f"{d}found ? {d}first{i} : {d}fallback{i}"))
    body.extend([VulVar(f"{d}row", f"Int<{row_bits}>", 0), VulVar(f"{d}value", f"Int<{payload}>", 0)])
    bus = "tags" if d == "r" else "wd"
    for i in range(ports):
        body.append(VulIf(VulExpr("bool").call(selected.at(i)), [
            VulAssign(f"{d}row", VulExpr(f"{d}a{i}").at(addr_bits - 1, bank_bits)),
            VulAssign(f"{d}value", slice_of(bus, i, payload)),
            turn.setnext((i + 1) % ports),
        ]))
    return body


def make_bank(spec, arguments, reply_type):
    reads, writes = spec.integer("READ_PORTS"), spec.integer("WRITE_PORTS")
    bank_bits, row_bits = spec.integer("BANK_BITS"), spec.integer("ROW_BITS")
    width, tag = spec.integer("WIDTH"), spec.integer("TAG_WIDTH")
    rturn = VulRegister("rturn", f"Int<{max(1, (reads - 1).bit_length())}>")
    wturn = VulRegister("wturn", f"Int<{max(1, (writes - 1).bit_length())}>")
    route = VulRegister("route", f"Int<{reads}>", ports=2)
    saved_tag = VulRegister("saved_tag", f"Int<{tag}>")
    forwarding = VulRegister("forwarding", "bool")
    bypass = VulRegister("bypass", f"Int<{width}>")
    pipeline = [VulRegister(f"answer{stage}", reply_type)
                for stage in range(2, spec.integer("READ_LATENCY") + 1)]

    select_ports = VulService("select_ports", arguments=arguments, body=[
        *arbitrate("r", reads, rturn, bank_bits, row_bits, tag),
        *arbitrate("w", writes, wturn, bank_bits, row_bits, width),
        VulAssign("read_grants", "rsel"),
        VulAssign("write_grants", "wsel"),
        VulIf("wsel != 0", [VulExpr("mem.write").call("wrow", "wvalue", template=[0])]),
        VulIf("rsel != 0", [
            VulExpr("mem.readreq").call("rrow", template=[0]),
            route.setnext("rsel", port=0),
            saved_tag.setnext("rvalue"),
            forwarding.setnext("wsel != 0 && rrow == wrow"),
            bypass.setnext("wvalue"),
        ]),
    ])
    tick = VulTick([
        route.setnext(0, port=1),
        VulVar("response", reply_type, 0),
        VulIf("route.get() != 0", [
            VulVar("word", "auto", "forwarding.get() ? bypass.get() : mem.readdata<0>()"),
            VulAssign("response", VulExpr("Cat").call(route.get(), saved_tag.get(), "word")),
        ]),
        pipeline[0].setnext("response"),
        *(dst.setnext(src.get()) for src, dst in zip(pipeline, pipeline[1:])),
    ])
    return VulModule([
        VulBram("mem", f"Int<{width}>", spec.integer("ROWS")),
        rturn, wturn, route, saved_tag, forwarding, bypass, *pipeline,
        select_ports, tick, VulQuery("reply", reply_type, body=[VulReturn(pipeline[-1].get())]),
    ])


def issue(arguments, banks):
    # Forward the public inputs unchanged. Each bank gets its own grant outputs.
    grants = [arg for arg in arguments if arg.direction == "RESP"]
    body = [VulAssign(arg.name, 0) for arg in grants]
    for b in range(banks):
        outputs = {arg.name: f"{arg.name}_{b}" for arg in grants}
        body.extend(VulVar(outputs[arg.name], arg.type) for arg in grants)
        actuals = [outputs.get(arg.name, arg.name) for arg in arguments]
        body.append(VulExpr("access_bank").call(b, *actuals, template=[b]))
        for name, local in outputs.items():
            body.append(VulAssign(name, f"{name} | {local}"))
    return VulServiceImpl("issue", body)


def responses(reads, banks, response_bits):
    body = [VulVar("banks", "auto", VulExpr("replies").call())]
    data = response_bits - 1
    lanes = [f"lane{i}" for i in range(reads)]
    for i, name in enumerate(lanes):
        body.append(VulVar(name, f"Int<{response_bits}>", 0))
        for b in range(banks):
            reply = VulExpr(f"banks[{b}]")
            valid = VulExpr("bool").call(reply.at(data + i))
            packed = VulExpr("Cat").call("Int<1>(1)", reply.at(data - 1, 0))
            body.append(VulIf(valid, [VulAssign(name, packed)]))
    result = lanes[0] if reads == 1 else VulExpr("Cat").call(*reversed(lanes))
    body.append(VulReturn(result))
    return VulQueryImpl("responses", body=body)


@generate
def build(spec: Spec) -> VulModule:
    banks, reads = spec.integer("BANKS"), spec.integer("READ_PORTS")
    response_bits = spec.integer("RESPONSE_BITS")
    arguments = spec.services["issue"].arguments
    local = [VulArg("bank", f"Int<{spec.integer('BANK_BITS')}>"), *arguments]
    reply_type = f"Int<{reads + response_bits - 1}>"
    bank = make_bank(spec, local, reply_type)
    return VulModule([
        VulChild("Bank", "storage", dims=[banks]),
        VulUseChildService("storage[*]", "select_ports", "access_bank", arguments=local),
        VulUseChildQuery("storage[*]", "reply", "replies", reply_type),
        issue(arguments, banks),
        responses(reads, banks, response_bits),
    ], private_modules={"Bank.vul": bank})
