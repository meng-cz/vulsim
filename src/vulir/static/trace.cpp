#include "capture_inputs.hpp"
#include "model.hpp"

namespace vulir::statics {
Json captureTrace(const ObservationPlan &plan, const Nodes &nodes) {
    Json out = {{"signals",Json::array()},{"breaks",Json::array()}};
    auto &signals = out.at("signals");
    std::map<string,size_t> indices;
    for (size_t i = 0; i < nodes.size(); ++i) {
        auto found = plan.table.find(nodes[i]->instance_id);
        if (found == plan.table.end()) continue;
        auto prefix = nodes[i]->concatInstancePath(".") + ".";
        for (const auto &sig : found->second) {
            indices.emplace(prefix + sig.signal_path, signals.size());
            signals.push_back({{"instance","I" + std::to_string(i)},{"path",sig.signal_path},
                               {"bits",sig.bit_width},{"fixint",sig.is_fixint},{"signed",sig.is_signed},
                               {"kind",traceKinds.at(sig.kind)},{"slot",sig.slot}});
        }
    }
    if (!plan.breaks.empty()) out["history"] = std::to_string(plan.history);
    for (const auto &bp : plan.breaks) {
        auto conditions = Json::array();
        for (const auto &c : bp.conditions)
            conditions.push_back({{"signal",indices.at(c.runtime_signal_name)},{"userRef",c.user_signal_ref},
                                  {"runtimeName",c.runtime_signal_name},{"comparison",c.comparison},
                                  {"expectedBits",c.expected_bits},{"expectedDisplay",c.expected_display},
                                  {"signed",c.is_signed},{"requireSample",c.require_sample}});
        out.at("breaks").push_back({{"display",bp.expr_text},{"conditions",std::move(conditions)}});
    }
    return out;
}
} // namespace vulir::statics
