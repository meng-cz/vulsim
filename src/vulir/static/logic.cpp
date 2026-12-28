#include "capture_definitions.hpp"

namespace vulir::statics {
Json captureBlock(const vector<string> &fragments) {
    string text;
    Json ends = Json::array();
    for (const auto &fragment : fragments) {
        text += fragment;
        ends.push_back(text.size());
    }
    return {{"code",writeCodeJson(text)}, {"ends",std::move(ends)}};
}

namespace defs {
Json captureLogic(Writer &writer, const Instance &m, bool sim) {
    auto behaviors = [](const auto &blocks) {
        Json list = Json::array();
        for (const auto &[name,b] : blocks) {
            Json item = {{"port",name},{"body",captureBlock(b.codelines)}};
            if (b.with_priority) item["priority"] = b.priority;
            if (!b.cond_codelines.empty()) item["ready"] = captureBlock(b.cond_codelines);
            list.push_back(std::move(item));
        }
        std::sort(list.begin(),list.end(),[](const Json &a, const Json &b) { return a.at("port") < b.at("port"); });
        return list;
    };
    Json ticks = Json::array(), pipelines = Json::array();
    for (const auto &t : m.tick_blocks) {
        Json tick = {{"body",captureBlock(t.codelines)}};
        if (!t.staged_pipeline.empty())
            tick["stage"] = {{"pipeline",t.staged_pipeline},{"name",t.stage_name},{"stopSites",stopSites(t.codelines)}};
        ticks.push_back(std::move(tick));
    }
    for (const auto &p : m.pipelines) {
        Json calls = Json::array();
        for (const auto &c : p.calls) {
            Json call = {{"port",c.name},{"slots",c.slots},{"begin",c.begin},{"argsBegin",c.args_begin},{"end",c.end}};
            if (!c.coordinates.empty()) call["coordinates"] = writeCodeJson(c.coordinates);
            calls.push_back(std::move(call));
        }
        pipelines.push_back({{"name",p.name},{"latency",p.latency},{"decomp",p.decomp},{"endpoints",p.endpoints},
                             {"body",captureBlock(p.codelines)},{"requestStages",p.requests},
                             {"calls",std::move(calls)},{"returns",p.returns}});
    }
    return {{"headers",sim ? Json(m.simulation_headers) : Json::array()},{"objects",captureObjects(writer,m)},
            {"services",behaviors(m.serv_logic_blocks)},{"queries",behaviors(m.query_logic_blocks)},
            {"ticks",std::move(ticks)},{"pipelines",std::move(pipelines)}};
}
} // namespace defs
} // namespace vulir::statics
