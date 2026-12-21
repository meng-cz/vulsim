#include "detail.hpp"
#include "common.hpp"
#include "apiinline/utils.hpp"

namespace rtlgen::detail {
namespace {
using std::to_string;

string clockWire(uint32_t id) { return "__vul_c" + to_string(id); }
string clockSignal(const VulStaticModuleInstance &m, uint32_t id) {
    return m.clock_id == id ? "clk" : clockWire(id);
}
string enable(const VulClockPlan &plan, uint32_t id) {
    return plan.clocks[id].divisor == 1 ? "1'b1" : "__vul_e" + to_string(id);
}
string queueBase(const string &name, bool enq) {
    return "__vul_async_q_" + name + (enq ? "_enq_" : "_deq_");
}

string packed(uint32_t width) { return width == 1 ? "" : "[" + to_string(width-1) + ":0] "; }

uint32_t dataWidth(const VulStaticTypeSignature &type, const VulStaticBundleLib &lib, vector<FlatField> &fields) {
    uint32_t bits = 0;
    flatten_type_signature(type, lib, "value", bits, fields);
    return bits;
}

// Use real overload resolution for the distinction between an integer count
// and an Int<W> mask, including when the argument is a variable or expression.
void emitCaller(RTLGenContext &ctx, const string &name, const VulAsyncPort &p,
                const string &base, const vector<FlatField> &fields, uint32_t bits) {
    const string prefix = "__vul_async_" + name + "_";
    const string lanes = to_string(p.width);
    const string batch = p.width == 1 ? p.type.toString() :
        "std::array<" + p.type.toString() + ", " + lanes + ">";
    const string error = base + "error";
    if (!ctx.release) {
        ctx.rtl_decl.push_back("wire " + error + ";\n");
        ctx.rtl_logicports.push_back("." + error + "(" + error + ")");
        ctx.hls_arguments.push_back("bool &" + error);
        ctx.hls_init.push_back(error + " = false;\n");
        ctx.rtl_logic.push_back("always @(posedge clk) if (rstn && " + error +
            ") $fatal(1, \"ASYNCQUEUE invalid call: " + name + "\");\n");
    }
    string code = "uint8_t " + prefix + (p.enq ? "ready" : "valid") + "() { return " + base + "count; }\n";
    const string mask = "Int<" + lanes + ">";
    if (p.enq) {
        code += "void " + prefix + "enq(" + batch + " values, " + mask + " select) {\n";
        code += "  " + base + "mask = select;\n";
    } else {
        code += batch + " " + prefix + "deq() {\n  " + batch + " values{};\n";
    }
    if (!ctx.release) code += "  if (" + base + "fire) " + error + " = true;\n";
    code += "  " + base + "fire = true;\n";
    for (uint32_t i = 0; i < p.width; ++i) {
        const auto value = p.width == 1 ? "values" : "values[" + to_string(i) + "]";
        for (auto field : fields) {
            field.offset += i * bits;
            const auto item = flatFieldValueExpr(value, field.name);
            field.name = item;
            if (p.enq)
                code += "  " + uintExtractExpr(base + "data", field.offset + field.width - 1, field.offset) +
                        " = " + packFlatFieldExpr(field, item) + ";\n";
            else code += "  " + item + " = " + typedExtractExpr(field, base + "data") + ";\n";
        }
    }
    if (!p.enq) code += "  return values;\n";
    code += "}\n";
    if (p.enq) {
        code += "void " + prefix + "enq(" + batch + " values, uint8_t num) {\n";
        if (!ctx.release && p.width < 255)
            code += "  if (num > " + lanes + ") " + error + " = true;\n";
        code += "  " + mask + " select = 0;\n";
        for (uint32_t i = 0; i < p.width; ++i)
            code += "  select.at<" + to_string(i) + ">() = num > " + to_string(i) + ";\n";
        code += "  " + prefix + "enq(values, select);\n}\n";
        code += "void " + prefix + "enq(" + batch + " values) { " + prefix +
                "enq(values, uint8_t(" + lanes + ")); }\n";
    }
    ctx.async_helpers.push_back(code);
    ctx.async_helpers_debug.push_back(ctx.declaration(name));
}
} // namespace

void emitAsyncQueues(RTLGenContext &ctx) {
    const auto &m = ctx.module;
    const auto &plan = *m.clock_plan;
    if (m.instance_decl_name.empty()) {
        for (const auto &[name,id] : plan.sources) {
            if (!id) continue;
            ctx.rtl_ports.push_back("input wire clk_" + name);
            ctx.rtl_decl.push_back("wire " + clockWire(id) + " = clk_" + name + ";\n");
        }
        for (uint32_t id = 1; id < plan.clocks.size(); ++id) {
            const auto &c = plan.clocks[id];
            if (c.divisor == 1) continue;
            const auto base = clockWire(id);
            ctx.rtl_decl.push_back("wire " + base + ", " + base + "_active;\n");
            ctx.rtl_inst.push_back("VulClockDivider #(.Ratio(" + to_string(c.divisor) +
                "), .Phase(" + to_string(c.phase) + ")) __vul_div_" +
                to_string(id) + " (.clk(" + clockSignal(m,c.parent) + "), .rstn(rstn), .child_clk(" +
                base + "), .active(" + base + "_active));\n");
            ctx.rtl_decl.push_back("wire " + enable(plan,id) + " = " + enable(plan,c.parent) +
                                   " && " + base + "_active;\n");
        }
    } else {
        for (const auto &wire : m.clock_wires) ctx.rtl_ports.push_back("input wire " + wire);
    }
    for (const auto &[name,q] : ctx.module.async_queues) {
        EmissionScope origin(ctx, ctx.declaration(name));
        vector<FlatField> fields;
        auto bits = dataWidth(q.type, ctx.local_bundlelib, fields);
        auto in = queueBase(name,true), out = queueBase(name,false);
        for (bool enq : {true,false})
            for (const auto &pin : asyncPins(enq, enq ? q.enq_width : q.deq_width, bits))
                ctx.rtl_decl.push_back("wire " + packed(pin.width) + (enq ? in : out) + pin.name + ";\n");
        const auto &c = m.queue_clocks.at(name);
        // Related queues advance at the common source with separate strobes.
        // Unrelated domains sample the ungated port at its actual leaf clock.
        const string clocks = c.cdc
            ? ".wclk(" + clockSignal(m,c.writer) + "), .rclk(" + clockSignal(m,c.reader) + ")"
            : ".clk(" + clockSignal(m,plan.clocks[c.writer].source) + ")";
        const string push = (c.cdc ? "" : enable(plan,c.writer) + " && ") + in + "fire";
        const string pop = (c.cdc ? "" : enable(plan,c.reader) + " && ") + out + "fire";
        const string fifo = c.cdc ? "VulCdcQueue" : "VulAsyncQueue";
        ctx.rtl_inst.push_back(fifo + " #(.Width(" + to_string(bits) + "), .Depth(" + to_string(q.depth) +
            "), .E(" + to_string(q.enq_width) + "), .D(" + to_string(q.deq_width) +
            "), .Check(" + (ctx.release ? "1'b0" : "1'b1") + ")) __vul_async_fifo_" + name +
            " (\n  " + clocks + ", .rstn(rstn), .ready(" + in + "count), .push(" + push + "), .mask(" +
            in + "mask), .in_data(" + in + "data),\n  .valid(" + out + "count), .pop(" + pop +
            "), .out_data(" + out + "data));\n");
    }
    for (const auto &[name,p] : ctx.module.async_ports) {
        EmissionScope origin(ctx, ctx.declaration(name));
        vector<FlatField> fields;
        auto bits = dataWidth(p.type, ctx.local_bundlelib, fields);
        const auto base = p.queue.empty() ? asyncPortBase(name) : queueBase(p.queue,p.enq);
        for (const auto &pin : asyncPins(p.enq,p.width,bits)) {
            const auto wire = base + pin.name;
            if (p.queue.empty())
                ctx.rtl_ports.push_back(string(pin.input ? "input wire " : "output wire ") + packed(pin.width) + wire);
            if (p.forwarded) continue;
            ctx.rtl_logicports.push_back("." + wire + "(" + wire + ")");
            ctx.hls_arguments.push_back(pin.input ? "const " + pin.type + " " + wire : pin.type + " &" + wire);
            if (!pin.input) ctx.hls_init.push_back(wire + " = 0;\n");
        }
        if (!p.forwarded) emitCaller(ctx,name,p,base,fields,bits);
    }
}

void bindAsyncChild(RTLGenContext &ctx, const VulStaticModuleInstance &child,
                    const vector<const VulAsyncRoute *> &routes, vector<string> &bindings) {
    bindings.front() = ".clk(" + clockSignal(ctx.module,child.clock_id) + ")";
    for (const auto &wire : child.clock_wires) {
        const auto source = wire == clockWire(ctx.module.clock_id) ? "clk" : wire;
        bindings.push_back("." + wire + "(" + source + ")");
    }
    for (const auto *route : routes) {
        const auto &r = *route;
        const auto &p = child.async_ports.at(r.port);
        const auto base = r.queue ? queueBase(r.target,r.enq) : asyncPortBase(r.target);
        vector<FlatField> fields;
        auto bits = dataWidth(p.type, ctx.local_bundlelib, fields);
        for (const auto &pin : asyncPins(r.enq,p.width,bits)) {
            auto wire = base + pin.name;
            bindings.push_back("." + asyncPortBase(r.port) + pin.name + "(" + wire + ")");
        }
    }
}
} // namespace rtlgen::detail
