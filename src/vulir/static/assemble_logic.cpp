#include "definitions.hpp"

namespace vulir::statics::defs {
void assembleLogic(const Reader &reader, const Json &logic, Instance &m, const VulStaticBundleLib &globals) {
    for (const auto &id : logic.at("headers"))
        m.simulation_headers.push_back(str(reader.root.at("files").at(staticIndex<'F'>(id)).at("path")));
    assembleObjects(reader,logic.at("objects"),m,mergeStaticBundleLibs(globals,m.local_bundles));
    VulLogicBlockID next = 0;
    auto behaviors = [&](const Json &items, auto &blocks) {
        for (const auto &item : items) {
            auto &b = blocks[str(item.at("port"))];
            b.block_id = next++;
            b.codelines = assembleBlock(item.at("body"));
            b.with_priority = item.contains("priority");
            b.priority = item.value("priority",0);
            if (item.contains("ready")) b.cond_codelines = assembleBlock(item.at("ready"));
        }
    };
    behaviors(logic.at("services"),m.serv_logic_blocks);
    behaviors(logic.at("queries"),m.query_logic_blocks);
    for (const auto &tick : logic.at("ticks")) {
        auto &t = m.tick_blocks.emplace_back();
        t.codelines = assembleBlock(tick.at("body"));
        if (tick.contains("stage")) {
            t.staged_pipeline = str(tick.at("stage").at("pipeline"));
            t.stage_name = str(tick.at("stage").at("name"));
        }
    }
    for (const auto &item : logic.at("pipelines")) {
        auto &p = m.pipelines.emplace_back();
        p.name = str(item.at("name"));
        p.latency = item.at("latency");
        p.decomp = item.at("decomp");
        p.requests = item.at("requestStages").get<map<string,int>>();
        p.endpoints = item.at("endpoints").get<vector<string>>();
        p.codelines = assembleBlock(item.at("body"));
        p.returns = item.at("returns").get<vector<uint32_t>>();
        for (const auto &call : item.at("calls")) {
            auto &c = p.calls.emplace_back();
            c.name = str(call.at("port"));
            if (call.contains("coordinates")) c.coordinates = str(call.at("coordinates").at("text"));
            c.slots = call.at("slots").get<vector<uint32_t>>();
            c.begin = call.at("begin");
            c.args_begin = call.at("argsBegin");
            c.end = call.at("end");
        }
    }
}
} // namespace vulir::statics::defs
