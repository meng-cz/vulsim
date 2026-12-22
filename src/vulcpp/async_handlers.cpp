#include "module_handlers.hpp"
#include "common.hpp"

namespace {
using cppparse::MacroEntry;

map<string, string> attributes(const MacroEntry &entry, size_t start, const unordered_set<string> &allowed) {
    if (entry.has_body || entry.args.size() < start)
        throw VulException(entry.name + " requires a declaration without a body");
    map<string, string> attrs;
    for (size_t i = start; i < entry.args.size(); ++i) {
        auto item = parseKeyValueArg(entry.args[i]);
        if (!item || !allowed.contains(item->first) || item->second.empty() ||
            !attrs.emplace(item->first, item->second).second)
            throw VulException(entry.name + " invalid or duplicate attribute: " + entry.args[i]);
    }
    return attrs;
}

template<bool Enq>
class AsyncEndpoint : public VCPPModuleHandler {
    string name() const override { return Enq ? "ASYNCENQ" : "ASYNCDEQ"; }
    void run(VCPPModuleContext &ctx, const MacroEntry &e) override {
        if (ctx.is_global_header) throw VulException(name() + " requires module scope");
        auto attrs = attributes(e, 1, {"type", "width"});
        ctx.declareName(e.args[0], name(), e);
        ctx.temp.async_ports.push_back({e.args[0], attrs["type"], attrs["width"], Enq});
    }
};

class AsyncQueue : public VCPPModuleHandler {
    string name() const override { return "ASYNCQUEUE"; }
    void run(VCPPModuleContext &ctx, const MacroEntry &e) override {
        if (ctx.is_global_header) throw VulException(name() + " requires module scope");
        auto attrs = attributes(e, 3, {"enq_width", "deq_width", "enq", "deq", "enq_alias", "deq_alias"});
        VulTempAsyncQueue q;
        q.name = e.args[0];
        q.type = e.args[1];
        q.depth = e.args[2];
        ctx.declareName(q.name, name(), e);
        auto alias = [&](const string &side) {
            if (attrs.contains(side) && attrs.contains(side + "_alias"))
                throw VulException("Duplicate ASYNCQUEUE " + side + " alias");
            auto value = attrs.contains(side) ? attrs[side] : attrs[side + "_alias"];
            if (!value.empty()) ctx.declareName(value, "ASYNCQUEUE alias", e);
            return value;
        };
        q.enq_alias = alias("enq");
        q.deq_alias = alias("deq");
        q.enq_width = attrs.contains("enq_width") ? attrs["enq_width"] : "1";
        q.deq_width = attrs.contains("deq_width") ? attrs["deq_width"] : "1";
        ctx.temp.async_queues.push_back(q);
    }
};

class ConnectAsync : public VCPPModuleHandler {
    string name() const override { return "CONNECT_ASYNCQUEUE"; }
    void run(VCPPModuleContext &ctx, const MacroEntry &e) override {
        if (ctx.is_global_header) throw VulException(name() + " requires module scope");
        const auto &a = e.args;
        if (e.has_body || a.size() < 2 || a.size() > 4)
            throw VulException("CONNECT_ASYNCQUEUE expects child.port, queue.enq/queue.deq or parent port");
        string left = a.size() == 2 ? a[0] : a[0] + "." + a[1];
        string right = a.size() == 4 ? a[2] + "." + a[3] : a.back();
        ctx.temp.async_connections.emplace_back(left, right);
    }
};

} // namespace

void VCPPModuleHandlerRegistry::registerAsyncHandlers() {
    register_handler(std::make_unique<AsyncEndpoint<true>>());
    register_handler(std::make_unique<AsyncEndpoint<false>>());
    register_handler(std::make_unique<AsyncQueue>());
    register_handler(std::make_unique<ConnectAsync>());
}
