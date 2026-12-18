#include "detail.hpp"

namespace simgen::detail {
void emitAsync(ModuleGenContext &ctx) {
    const auto &mod = ctx.mod;
    if (mod.async_ports.empty() && mod.async_queues.empty()) return;
    map<string, const VulAsyncRoute *> forwarded;
    for (const auto &r : mod.async_routes)
        if (!r.queue) forwarded.emplace(r.target, &r);
    ctx.decl_include_field.push_back("#include \"queues/asyncqueue.hpp\"\n");
    auto bind = [&](const VulAsyncRoute &route, const string &value) {
        const auto slot = ctx.children.slots.at(route.child);
        const auto &group = ctx.children.groups[slot.group];
        const auto access = group.indexed() ? "[" + std::to_string(slot.index) + "]." : "->";
        return group.field + access + "__vul_async_bind_" + route.port + "(" + value + ");\n";
    };
    auto endpoint = [](const string &queue, bool enq) {
        return "__vul_async_q_" + queue + (enq ? ".writer()" : ".reader()");
    };
    for (const auto &[name,q] : mod.async_queues) {
        const auto field = "__vul_async_q_" + name;
        ctx.decl_private_field.push_back("vulasync::Queue<" + q.type.toString() + ", " +
            std::to_string(q.depth) + ", " + std::to_string(q.enq_width) + ", " +
            std::to_string(q.deq_width) + (mod.queue_clocks.at(name).cdc ? ", true" : "") + "> " + field + ";\n");
        ctx.impl_sys_reset_field.push_back(field + ".reset();\n");
    }
    for (const auto &[name,p] : mod.async_ports) {
        string type = string(p.enq ? "vulasync::Enq<" : "vulasync::Deq<") + p.type.toString() +
                      ", " + std::to_string(p.width) + ">";
        if (!p.forwarded) ctx.decl_private_field.push_back(type + " " + name + ";\n");
        if (!p.queue.empty()) {
            ctx.impl_init_field.push_back(name + " = " + endpoint(p.queue, p.enq) + ";\n");
        } else {
            auto &out = ctx.decl_public_field;
            out.push_back("void __vul_async_bind_" + name + "(" + type + " __vul_endpoint) {\n");
            if (!p.forwarded) out.push_back(name + " = __vul_endpoint;\n");
            if (p.forwarded) out.push_back(bind(*forwarded.at(name), "__vul_endpoint"));
            out.push_back("}\n");
        }
    }
    for (const auto &r : mod.async_routes)
        if (r.queue) ctx.impl_init_field.push_back(bind(r, endpoint(r.target, r.enq)));
}
} // namespace simgen::detail
