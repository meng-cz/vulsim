#include "module_handlers.hpp"
#include "vulir/arguments.hpp"

namespace {
using vulir::Declaration;

template<bool Enq>
class AsyncEndpoint : public VCPPModuleHandler {
    string name() const override { return Enq ? "ASYNCENQ" : "ASYNCDEQ"; }
    void run(VCPPModuleContext &ctx, const Declaration &e) override {
        auto attrs = e.attrs;
        ctx.declareName(attrs.at("name"), name(), e);
        ctx.temp.async_ports.push_back({attrs.at("name"), attrs["type"], attrs["width"], Enq});
    }
};

class AsyncQueue : public VCPPModuleHandler {
    string name() const override { return "ASYNCQUEUE"; }
    void run(VCPPModuleContext &ctx, const Declaration &e) override {
        auto attrs = e.attrs;
        VulTempAsyncQueue q;
        q.name = attrs.at("name");
        q.type = attrs.at("type");
        q.depth = attrs.at("depth");
        ctx.declareName(q.name, name(), e);
        auto alias = [&](const string &side) {
            auto value = attrs[side];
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
    void run(VCPPModuleContext &ctx, const Declaration &e) override {
        ctx.temp.async_connections.emplace_back(e.left.value(), e.right.value(), e.source);
    }
};

} // namespace

void VCPPModuleHandlerRegistry::registerAsyncHandlers() {
    register_handler(std::make_unique<AsyncEndpoint<true>>());
    register_handler(std::make_unique<AsyncEndpoint<false>>());
    register_handler(std::make_unique<AsyncQueue>());
    register_handler(std::make_unique<ConnectAsync>());
}
