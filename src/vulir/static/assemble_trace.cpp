#include "bridge.hpp"
#include "inputs.hpp"
#include "model.hpp"

namespace vulir::statics {
namespace {
TraceKind kind(const Json &name) {
    for (const auto &[k,s] : traceKinds) if (name == s) return k;
    raiseDiagnostic(failure(ErrorCode::IR_SCHEMA, "Unknown trace kind", "/inputs/trace/signals"));
}
} // namespace

ObservationPlan assembleTrace(const Json &trace, const Nodes &nodes) {
    ObservationPlan plan;
    plan.enabled = true;
    if (trace.contains("history")) plan.history = std::stoull(trace.at("history").get<string>());
    for (const auto &sig : trace.at("signals")) {
        auto i = staticIndex<'I'>(sig.at("instance"));
        plan.table[nodes.at(i)->instance_id].push_back({sig.at("path"),sig.at("bits"),
            sig.at("fixint"),sig.at("signed"),kind(sig.at("kind")),sig.at("slot")});
    }
    for (const auto &bp : trace.at("breaks")) {
        auto &spec = plan.breaks.emplace_back();
        spec.expr_text = bp.at("display");
        for (const auto &c : bp.at("conditions"))
            spec.conditions.push_back({c.at("userRef"),c.at("runtimeName"),c.at("expectedBits"),
                c.at("expectedDisplay"),c.at("comparison"),c.at("signed"),c.at("requireSample")});
    }
    return plan;
}
} // namespace vulir::statics
